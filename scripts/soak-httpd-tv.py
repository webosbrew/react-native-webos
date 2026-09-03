#!/usr/bin/env python
"""soak-httpd.py's job, done with the six modules a television actually has.

scripts/soak-httpd.py is the reference: a slow, counting file server whose --delay keeps
many requests genuinely in flight at once, so that the missing in-flight de-duplication in
platform/ImageLoader.cpp (a miss goes straight to sendCustomRequest, with no map of what is
already being fetched) shows up as eight log lines for one url instead of one.

It cannot run on the set. webOS ships a stripped Python 2.7.3, probed directly:

    MISSING BaseHTTPServer, SimpleHTTPServer, SocketServer, argparse, threading
    have socket, select, time, signal;  os.fork: True

So everything soak-httpd.py inherited from the standard library is written out here by hand:
the accept loop, the request parse, the file lookup, the response framing. Only socket,
select, os, sys, time, signal and errno are imported, and each of them was confirmed present
on the device.

WHY THIS RUNS ON THE TELEVISION AND NOT ON THE DESKTOP. The previous arrangement served
these PNGs from the development host through `ares-novacom -r` port forwarding. Over a
45-minute run the forward died nine times and the set logged 3,330 `Connection refused`
errors - about seven minutes of brokenness. A network path that degrades silently
manufactures precisely the linear memory ramp the soak is meant to confirm or refute, so the
server was moved onto the set, where there is no forward left to fail.

WHY A select() LOOP AND NOT fork-PER-CONNECTION. os.fork exists, and one child per request
would have been the shorter program. But this server shares a CPU and a memory budget with
the process being measured; forking eight times a second is load that the measurement would
have to be corrected for. One process, one loop, no children, flat RSS.

THE PROPERTY THAT MATTERS. The delay is a schedule, never a sleep. A request is parsed,
counted, logged, and its response is stamped `now + delay_ms`; the loop then goes back to
select() and accepts and parses everything else that arrives while that stamp matures. Eight
simultaneous requests therefore complete in ~delay, not 8x delay. Sleeping in the accept loop
instead would serialise them, and the concurrency the probe is measuring would be a property
of this server rather than of the image loader. Verified on the host against a 300 ms delay:
eight concurrent GETs returned in 0.306-0.309 s, all eight inside 0.310 s wall - not 2.4 s.

One thing the counting costs, worth knowing before reading an RSS trace of this process:
by_path keeps one entry per distinct path, and the probe's cache-busting query makes every
path distinct. At 8 req/s for 25 minutes that is ~12,000 keys, on the order of a megabyte,
and it is a straight line. Measured on the host: 1,000 unique paths added 72 kB, while 1,500
requests over 64 repeated paths added 16 kB, i.e. nothing. The ramp is the log, not a leak.

PYTHON 2.7 with the 3.x grammar it shares: no f-strings, no print(), no dict comprehensions
in the parts that matter, bytes handled explicitly so the same file runs on the desktop under
python3 while it is being developed and on the set under 2.7.3 when it is being used.

    python scripts/soak-httpd-tv.py /media/developer/temp/imgsoak --log /tmp/soak-httpd.log
    python3 scripts/soak-httpd-tv.py ./soak-images --delay 300 --port 8099

SIGTERM (or ^C) writes the summary soak-httpd.py writes - the total, and the count for every
distinct path - and the log lines are in soak-httpd.py's format, so greps written against one
server read the other.
"""

from __future__ import print_function

import errno
import os
import select
import signal
import socket
import sys
import time


# ---------------------------------------------------------------------------------------
# Counting and logging. Single-threaded, so unlike soak-httpd.py there is no lock: nothing
# can interleave between the increment and the write.
# ---------------------------------------------------------------------------------------

STATE = {
    'total': 0,
    'by_path': {},
    'log': None,          # open file object, or None
    'delay_ms': 300,
    'started': 0.0,
    'root': '.',
    'stop': None,         # set to a reason string by the signal handler
}


def note_request(path):
    """Count one request and append one line for it. Returns the new running total."""
    stamp = time.time()
    STATE['total'] += 1
    total = STATE['total']
    STATE['by_path'][path] = STATE['by_path'].get(path, 0) + 1
    log = STATE['log']
    if log is not None:
        # Byte-for-byte soak-httpd.py's line: wall clock, seconds since start, the path as
        # the client asked for it (query and all), running total. The elapsed column is what
        # a request rate is read off without doing arithmetic on timestamps.
        log.write('%s %8.3f %-40s total=%d\n'
                  % (time.strftime('%H:%M:%S', time.localtime(stamp)),
                     stamp - STATE['started'], path, total))
        # Flushed per line on purpose. A soak run is killed rather than exited, and a
        # buffered log is a log that loses its last few seconds - which are the ones worth
        # having.
        log.flush()
    return total


def write_summary(reason):
    """The lines the run is actually read for: totals, and the count for each path."""
    total = STATE['total']
    by_path = STATE['by_path']
    log = STATE['log']
    elapsed = time.time() - STATE['started']

    lines = []
    lines.append('[httpd] summary (%s) requests=%d paths=%d elapsed=%.1fs rate=%.2f/s'
                 % (reason, total, len(by_path), elapsed,
                    (total / elapsed) if elapsed > 0 else 0.0))
    # Busiest first: if there is no dedup, the head of this list is a wall of identical
    # counts equal to the tile count, which is the finding stated as data.
    items = sorted(by_path.items(), key=lambda kv: (-kv[1], kv[0]))
    for path, count in items:
        lines.append('[httpd]   %-48s %d' % (path, count))

    text = '\n'.join(lines) + '\n'
    sys.stdout.write(text)
    sys.stdout.flush()
    if log is not None:
        log.write(text)
        log.flush()


# ---------------------------------------------------------------------------------------
# The bits of the standard library that are missing from the set, written small.
# ---------------------------------------------------------------------------------------

def unquote(text):
    """%XX decoding, because urllib is not on the list of modules confirmed present.

    Only ever asked to decode filenames that gen-soak-images.py produced, so the failure
    mode for a malformed escape is to leave it alone rather than to raise.
    """
    if '%' not in text:
        return text
    parts = text.split('%')
    out = [parts[0]]
    for part in parts[1:]:
        try:
            out.append(chr(int(part[:2], 16)))
            out.append(part[2:])
        except ValueError:
            out.append('%')
            out.append(part)
    return ''.join(out)


CONTENT_TYPES = {
    '.png': 'image/png',
    '.jpg': 'image/jpeg',
    '.jpeg': 'image/jpeg',
    '.gif': 'image/gif',
    '.txt': 'text/plain',
}


def content_type_for(path):
    ext = os.path.splitext(path)[1].lower()
    return CONTENT_TYPES.get(ext, 'application/octet-stream')


STATUS_TEXT = {
    200: 'OK',
    400: 'Bad Request',
    403: 'Forbidden',
    404: 'Not Found',
    405: 'Method Not Allowed',
    500: 'Internal Server Error',
}


def build_response(status, body, ctype, with_body):
    """One buffer holding headers and body, ready to be handed to send() in pieces.

    HTTP/1.0 with an explicit `Connection: close`, which is what soak-httpd.py's handler
    did by default. One request per connection is wanted here: it makes the server's count
    and the loader's request count the same number, with no keep-alive bookkeeping in
    between, and it means a dropped client is unambiguous.
    """
    head = ['HTTP/1.0 %d %s' % (status, STATUS_TEXT.get(status, 'OK')),
            'Content-Type: ' + ctype,
            'Content-Length: %d' % len(body),
            'Connection: close',
            'Cache-Control: no-store',   # the probe's cache keys are its own business
            '', '']
    out = '\r\n'.join(head).encode('latin-1')
    if with_body:
        out += body
    return out


# ---------------------------------------------------------------------------------------
# Per-connection state.
#
# A connection is in exactly one of three phases, and select() is told about it accordingly:
#
#   'read'   waiting for the request line and headers; watched for readability.
#   'wait'   response built and stamped with a due time; watched for nothing at all.
#   'write'  due, and being drained into the socket; watched for writability.
#
# 'wait' is deliberately watched for nothing. It would be possible to notice a client that
# disappears during its delay by selecting for readability and seeing EOF, but a client that
# half-closes after sending its request is legal HTTP, and dropping its response would be a
# request the probe counts and the app never receives - a false negative in the one number
# this program exists to produce. A vanished client is discovered instead when the write
# fails, at most --delay milliseconds later, which costs nothing.
# ---------------------------------------------------------------------------------------

MAX_HEADER_BYTES = 16 * 1024   # a request line and headers; anything larger is not a client
READ_TIMEOUT = 30.0            # a connection that never finishes its request is abandoned
MAX_CONNECTIONS = 400          # select() dies past FD_SETSIZE; refuse before that, loudly


class Conn(object):
    __slots__ = ('sock', 'fd', 'phase', 'inbuf', 'outbuf', 'sent', 'due_at', 'deadline',
                 'path')

    def __init__(self, sock):
        self.sock = sock
        self.fd = sock.fileno()
        self.phase = 'read'
        self.inbuf = b''
        self.outbuf = b''
        self.sent = 0
        self.due_at = 0.0
        self.deadline = time.time() + READ_TIMEOUT
        self.path = '-'

    def close(self):
        try:
            self.sock.close()
        except Exception:
            # Closing a socket whose peer already went away can raise on some platforms.
            # There is nothing to do about it and nothing depending on it.
            pass


def transient(exc):
    """True for the errnos that mean 'not now', as opposed to 'this connection is over'."""
    err = getattr(exc, 'errno', None)
    if err is None and getattr(exc, 'args', None):
        err = exc.args[0]
    return err in (errno.EAGAIN, errno.EWOULDBLOCK, errno.EINTR)


def errno_of(exc):
    err = getattr(exc, 'errno', None)
    if err is None and getattr(exc, 'args', None):
        err = exc.args[0]
    return err


# ---------------------------------------------------------------------------------------
# Request handling.
# ---------------------------------------------------------------------------------------

def split_request(raw):
    """('GET', '/017.png?c=42') from the first line, or (None, reason)."""
    try:
        text = raw.decode('latin-1')
    except Exception:
        return None, 'undecodable request'
    line = text.split('\n', 1)[0].strip()
    if not line:
        return None, 'empty request line'
    bits = line.split()
    if len(bits) < 2:
        return None, 'malformed request line'
    target = bits[1]
    if not isinstance(target, str):
        # Python 2 only, where the latin-1 decode above produced unicode. Writing unicode
        # into the log would go through the ascii codec and raise on the first non-ASCII
        # byte in a request - which is a stray probe or a port scanner taking the server
        # down mid-soak, and losing the run. Back to bytes, where %-40s cannot fail.
        target = target.encode('latin-1')
    return bits[0].upper(), target


def resolve(target):
    """Map the requested target onto a file under the served root.

    Returns (status, absolute_path_or_None). The query string is stripped here and only
    here: the file lookup must ignore `?c=42`, while every log line and every summary count
    keeps it, because the cache-busting query is exactly how the probe forces a unique cache
    key and how requests per URL are counted afterwards.
    """
    path = target.split('?', 1)[0].split('#', 1)[0]
    path = unquote(path)
    if not path.startswith('/'):
        return 400, None
    # Rejected on the raw text as well as on the resolved path. `..` never appears in a
    # legitimate request from the probe, so refusing it outright costs nothing and does not
    # depend on getting the normalisation exactly right.
    if '..' in path or '\0' in path:
        return 403, None
    root = STATE['root']
    full = os.path.normpath(os.path.join(root, path.lstrip('/')))
    # Belt and braces: a symlink or an escape normpath did not catch still has to land
    # inside the root.
    if full != root and not full.startswith(root + os.sep):
        return 403, None
    if not os.path.isfile(full):
        return 404, None
    return 200, full


def prepare(conn, raw):
    """Parse one request, count it, and stamp the response with its due time."""
    method, target = split_request(raw)
    if method is None:
        conn.path = '-'
        conn.outbuf = build_response(400, b'bad request\n', 'text/plain', True)
    else:
        conn.path = target          # full, query included - the log wants it verbatim
        # Counted at parse time rather than at write time, so the timestamp in the log is
        # when the set asked, not when this server got round to answering. soak-httpd.py
        # counted in the same place, before its sleep.
        note_request(target)
        if method not in ('GET', 'HEAD'):
            conn.outbuf = build_response(405, b'method not allowed\n', 'text/plain', True)
        else:
            status, full = resolve(target)
            if status != 200:
                conn.outbuf = build_response(status, b'%d\n' % status, 'text/plain',
                                             method == 'GET')
            else:
                try:
                    handle = open(full, 'rb')
                    try:
                        body = handle.read()
                    finally:
                        handle.close()
                except (IOError, OSError):
                    # Unreadable but present: report it rather than dying. The server
                    # outliving the workload matters more than any single reply.
                    conn.outbuf = build_response(500, b'500\n', 'text/plain', True)
                else:
                    conn.outbuf = build_response(200, body, content_type_for(full),
                                                 method == 'GET')
    conn.sent = 0
    conn.phase = 'wait'
    conn.due_at = time.time() + STATE['delay_ms'] / 1000.0


def on_readable(conn):
    """Drain what the client sent. Returns False if the connection is finished with."""
    try:
        chunk = conn.sock.recv(4096)
    except socket.error as exc:
        if transient(exc):
            return True
        return False
    if not chunk:
        # EOF before a complete request: the client went away mid-handshake. Nothing was
        # counted, which is correct - it never asked for anything.
        return False
    conn.inbuf += chunk
    end = conn.inbuf.find(b'\r\n\r\n')
    if end < 0:
        # Also accepted, purely so that a `printf 'GET /x HTTP/1.0\n\n' | nc` by hand
        # behaves the same as a real client when this is being poked at on the set.
        end = conn.inbuf.find(b'\n\n')
        if end >= 0:
            end += 2
    else:
        end += 4
    if end < 0:
        if len(conn.inbuf) > MAX_HEADER_BYTES:
            return False
        return True
    prepare(conn, conn.inbuf[:end])
    return True


def on_writable(conn):
    """Push out what is left of the response. Returns False when done or broken."""
    try:
        n = conn.sock.send(conn.outbuf[conn.sent:])
    except socket.error as exc:
        if transient(exc):
            return True
        # EPIPE and ECONNRESET are the expected ending for a client that vanished, and are
        # not worth a line of output; anything else is worth knowing about but still only
        # costs this one connection. Either way the loop carries on: the server has to
        # outlive the workload or the whole run is lost.
        err = errno_of(exc)
        if err not in (errno.EPIPE, errno.ECONNRESET, errno.ENOTCONN, errno.ESHUTDOWN):
            sys.stderr.write('[httpd] write failed on %s: %s\n' % (conn.path, exc))
            sys.stderr.flush()
        return False
    conn.sent += n
    return conn.sent < len(conn.outbuf)


# ---------------------------------------------------------------------------------------
# The loop.
# ---------------------------------------------------------------------------------------

def serve(listener):
    conns = {}          # fd -> Conn
    listen_fd = listener.fileno()

    while STATE['stop'] is None:
        now = time.time()

        readable = [listen_fd]
        writable = []
        # The next thing that has to happen, in seconds. Capped at half a second so that a
        # signal arriving at an awkward moment is still noticed promptly, and so that the
        # read timeouts below get swept even on a completely idle server.
        timeout = 0.5
        for conn in list(conns.values()):
            if conn.phase == 'read':
                # Swept before it is handed to select(): a closed fd in the read set is an
                # EBADF that takes the whole loop down.
                if conn.deadline <= now:
                    drop(conns, conn)
                    continue
                readable.append(conn.fd)
                timeout = min(timeout, max(0.0, conn.deadline - now))
            elif conn.phase == 'wait':
                # Watched for nothing; woken by the clock. See the note above Conn.
                if conn.due_at <= now:
                    conn.phase = 'write'
                    writable.append(conn.fd)
                else:
                    timeout = min(timeout, conn.due_at - now)
            else:
                writable.append(conn.fd)

        try:
            r, w, _ = select.select(readable, writable, [], timeout)
        except select.error as exc:
            # Python 2.7 raises select.error(EINTR) when a signal lands mid-select; 3.5 and
            # later retry it internally. Either way, going round again is the right answer -
            # the stop flag is checked at the top of the loop.
            if errno_of(exc) == errno.EINTR:
                continue
            raise
        except (IOError, OSError) as exc:
            if errno_of(exc) == errno.EINTR:
                continue
            raise

        if listen_fd in r:
            accept_all(listener, conns)

        for fd in r:
            if fd == listen_fd:
                continue
            conn = conns.get(fd)
            if conn is not None and not on_readable(conn):
                drop(conns, conn)

        for fd in w:
            conn = conns.get(fd)
            if conn is not None and not on_writable(conn):
                drop(conns, conn)

    for conn in list(conns.values()):
        drop(conns, conn)


def drop(conns, conn):
    conns.pop(conn.fd, None)
    conn.close()


def accept_all(listener, conns):
    """Take everything that is queued, not just one, or a burst arrives one per select."""
    while True:
        try:
            sock, _addr = listener.accept()
        except socket.error as exc:
            if transient(exc):
                return
            err = errno_of(exc)
            if err in (errno.ECONNABORTED, errno.EMFILE, errno.ENFILE):
                # A connection that died in the backlog, or a file-descriptor ceiling. The
                # listener is still good; stop accepting for this pass rather than exiting.
                return
            raise
        if len(conns) >= MAX_CONNECTIONS:
            # select() cannot see past FD_SETSIZE, so refuse here rather than corrupt the
            # loop. Said out loud: a soak that hits this is a soak whose numbers need
            # explaining.
            sys.stderr.write('[httpd] at %d connections, refusing\n' % len(conns))
            sys.stderr.flush()
            try:
                sock.close()
            except Exception:
                pass
            continue
        sock.setblocking(0)
        try:
            sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        except (socket.error, AttributeError):
            # Nagle's algorithm would add up to 40 ms of its own to a response time that is
            # being measured, but not every stack lets it be turned off and it is not worth
            # refusing to run over.
            pass
        conns[sock.fileno()] = Conn(sock)


def install_signal_handlers():
    def on_signal(signum, _frame):
        # Only a flag. The summary is written from the loop, where the log file is not
        # halfway through a line and the listening socket can be closed properly - the next
        # run has to be able to bind this port immediately.
        STATE['stop'] = 'signal %d' % signum

    signal.signal(signal.SIGTERM, on_signal)
    signal.signal(signal.SIGINT, on_signal)
    try:
        # Python normally does this itself, so that a write to a dead peer raises EPIPE
        # instead of killing the process. Repeated here because losing the server to a
        # client that closed early would lose the run.
        signal.signal(signal.SIGPIPE, signal.SIG_IGN)
    except (AttributeError, ValueError):
        pass


def parse_args(argv):
    """No argparse: the television has not got it. Same flags as soak-httpd.py.

    Anything unrecognised is an error rather than a silent default, because a mis-parsed
    port is a run that measures nothing.
    """
    class Args(object):
        directory = '.'
        host = '127.0.0.1'
        port = 8099
        delay = 300
        log = 'soak-httpd.log'

    args = Args()
    rest = list(argv)
    while rest:
        item = rest.pop(0)
        if item in ('-h', '--help'):
            sys.stdout.write(__doc__)
            raise SystemExit(0)
        if item in ('--host', '--port', '--delay', '--log'):
            if not rest:
                raise SystemExit('soak-httpd-tv: %s needs a value' % item)
            value = rest.pop(0)
            if item == '--host':
                args.host = value
            elif item == '--port':
                args.port = int(value)
            elif item == '--delay':
                args.delay = int(value)
            else:
                args.log = value
        elif item.startswith('-'):
            raise SystemExit('soak-httpd-tv: unknown option %s' % item)
        else:
            args.directory = item
    return args


def main(argv):
    args = parse_args(argv)

    directory = os.path.abspath(args.directory)
    if not os.path.isdir(directory):
        raise SystemExit('soak-httpd-tv: not a directory: ' + directory)
    log_path = os.path.abspath(args.log)

    STATE['delay_ms'] = args.delay
    STATE['started'] = time.time()
    STATE['root'] = directory
    STATE['log'] = open(log_path, 'a')
    STATE['log'].write('[httpd] start %s dir=%s bind=%s:%d delay=%dms\n'
                       % (time.strftime('%Y-%m-%d %H:%M:%S'), directory,
                          args.host, args.port, args.delay))
    STATE['log'].flush()

    install_signal_handlers()

    listener = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    # A soak run is restarted often, and a socket left in TIME_WAIT would make the next
    # start fail with "Address already in use" for a reason unrelated to the test.
    listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    listener.bind((args.host, args.port))
    listener.listen(128)
    listener.setblocking(0)

    count = len([n for n in os.listdir(directory) if n.endswith('.png')])
    print('[httpd] serving %d png(s) from %s' % (count, directory))
    print('[httpd] http://%s:%d/  delay=%dms log=%s' % (args.host, args.port,
                                                        args.delay, log_path))
    print('[httpd] select() loop, no threads, no forks')
    print('[httpd] SIGTERM or ^C writes the summary')
    sys.stdout.flush()

    try:
        serve(listener)
    finally:
        try:
            listener.close()
        except Exception:
            pass
        write_summary(STATE['stop'] or 'loop returned')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
