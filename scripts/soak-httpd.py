#!/usr/bin/env python
"""A slow, counting, threaded file server, for measuring what the image loader asks for.

probe-imghttp.js asks two questions about platform/ImageLoader.cpp that cannot be answered
from the JavaScript side at all, because both are about requests the app never sees:

  Does one url mounted by eight <Image> views produce one request or eight? There is no
  in-flight map in ImageLoader::load (platform/ImageLoader.cpp:241) - a hit is served from
  cache_ and everything else goes straight to sendCustomRequest - so eight simultaneous
  misses on the same key should be eight separate GETs. Only the server can count them.

  Does unmounting abort the reply? deliver() drops the image when the owner is gone
  (platform/ImageLoader.cpp:152-161), but the QNetworkReply is not aborted (:257-268), so
  the bytes are fetched, decoded and cached for a view that no longer exists. Again, only
  the server knows whether the request was still served.

Hence the three things this does that python -m SimpleHTTPServer does not:

  --delay widens the in-flight window. With a 300 ms delay, eight requests issued in the
  same frame are all outstanding at once, which is what makes the missing dedup visible
  rather than a race the probe might lose. It also gives the cancel phase something to
  cancel: the probe unmounts after ~100 ms, so a reply that is really aborted never gets a
  response written, and one that is not shows up in the log anyway.

  ThreadingMixIn, for the same reason. A serialising server would answer those eight
  requests one after another and the concurrency being measured would be an artefact of the
  server rather than a property of the loader.

  Every request is counted and written down, with a running total, so the ratio of requests
  to mounts is read off the log rather than guessed at.

PYTHON 2.7. The television has 2.7.3 and nothing else, so: no f-strings, no print(), no
subprocess.run, and the module names are the 2.x ones. It also runs unchanged on Python 3 -
the imports fall back - because it is developed on a desktop and run on a TV.

  python scripts/soak-httpd.py /media/developer/temp/imgsoak --log /tmp/soak-httpd.log
  python3 scripts/soak-httpd.py ./soak-images --delay 300 --port 8099

Stop it with SIGTERM (or ^C) and it writes a summary: the total, and the count for every
distinct path. Eight lines of `/017.png?c=42  8` is the answer to the dedup question in the
plainest form it has.
"""

from __future__ import print_function

try:
    import argparse
except ImportError:  # webOS ships a trimmed Python 2.7 with no argparse
    argparse = None
import os
import signal
import sys
import threading
import time

try:
    # Python 2.7 - the television's only interpreter.
    from BaseHTTPServer import HTTPServer
    from SimpleHTTPServer import SimpleHTTPRequestHandler
    from SocketServer import ThreadingMixIn
except ImportError:
    # Python 3, for developing this on a desktop.
    from http.server import HTTPServer, SimpleHTTPRequestHandler
    from socketserver import ThreadingMixIn


# Shared across handler threads, so every read and write of it holds the lock. The counts
# are the whole output of this program; losing one to a race would be losing the answer.
STATE = {
    'lock': threading.Lock(),
    'total': 0,
    'by_path': {},
    'log': None,          # open file object, or None
    'delay_ms': 300,
    'started': 0.0,
}


def note_request(path):
    """Count one request and append one line for it. Returns the new running total."""
    stamp = time.time()
    lock = STATE['lock']
    lock.acquire()
    try:
        STATE['total'] += 1
        total = STATE['total']
        STATE['by_path'][path] = STATE['by_path'].get(path, 0) + 1
        log = STATE['log']
        if log is not None:
            # Seconds since start as well as the wall clock: the wall clock lines up with
            # the probe's own output, and the elapsed column is what a request-rate is read
            # from without doing arithmetic on timestamps.
            log.write('%s %8.3f %-40s total=%d\n'
                      % (time.strftime('%H:%M:%S', time.localtime(stamp)),
                         stamp - STATE['started'], path, total))
            # Flushed per line on purpose. A soak run is killed rather than exited, and a
            # buffered log is a log that loses its last few seconds - which are the ones
            # worth having.
            log.flush()
    finally:
        lock.release()
    return total


def write_summary(reason):
    """The line the run is actually read for: totals, and the count for each path."""
    lock = STATE['lock']
    lock.acquire()
    try:
        total = STATE['total']
        by_path = dict(STATE['by_path'])
        log = STATE['log']
        elapsed = time.time() - STATE['started']
    finally:
        lock.release()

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


class Handler(SimpleHTTPRequestHandler):
    """SimpleHTTPRequestHandler, plus a counter and a deliberate delay."""

    # HTTP/1.0, which is this handler's default, closes the connection after every response.
    # That is wanted: it keeps one request one connection, so the server's count and the
    # loader's request count are the same number with no keep-alive bookkeeping in between.

    def do_GET(self):
        total = note_request(self.path)
        self._stall()
        SimpleHTTPRequestHandler.do_GET(self)
        return total

    def do_HEAD(self):
        note_request(self.path)
        self._stall()
        SimpleHTTPRequestHandler.do_HEAD(self)

    def _stall(self):
        """Sleep before answering, so concurrent requests really do overlap."""
        delay = STATE['delay_ms']
        if delay > 0:
            time.sleep(delay / 1000.0)

    def log_message(self, fmt, *args):
        # Silenced: note_request already writes a better line, and stderr chatter from
        # eight threads at once interleaves into something unreadable.
        pass


class Server(ThreadingMixIn, HTTPServer):
    # Without this, eight simultaneous GETs are answered one after another and every
    # concurrency question this server exists to answer is answered by the server instead
    # of by the thing under test.
    daemon_threads = True
    # A soak run is restarted often, and a socket left in TIME_WAIT would make the next
    # start fail with "Address already in use" for a reason unrelated to the test.
    allow_reuse_address = True


def install_signal_handlers():
    def on_signal(signum, frame):
        write_summary('signal %d' % signum)
        # os._exit rather than sys.exit: this runs on the main thread while worker threads
        # are inside a sleep, and an orderly shutdown would wait out the last --delay for
        # each of them. The summary is already written and flushed by this point.
        os._exit(0)

    signal.signal(signal.SIGTERM, on_signal)
    signal.signal(signal.SIGINT, on_signal)


def main(argv):
    if argparse is None:
        # Hand-rolled equivalent, so this runs on a television's stripped Python 2.7.
        # Supports exactly the flags below; anything else is an error rather than a
        # silent default, because a mis-parsed port is a run that measures nothing.
        class _Args(object):
            directory = '.'
            host = '127.0.0.1'
            port = 8099
            delay = 300
            log = 'soak-httpd.log'
        args = _Args()
        rest = list(argv)
        while rest:
            item = rest.pop(0)
            if item in ('--host', '--port', '--delay', '--log'):
                if not rest:
                    raise SystemExit('soak-httpd: %s needs a value' % item)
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
                raise SystemExit('soak-httpd: unknown option %s' % item)
            else:
                args.directory = item
    else:
        ap = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
        ap.add_argument('directory', nargs='?', default='.',
                        help='directory of PNGs to serve (default: the current directory)')
        ap.add_argument('--host', default='127.0.0.1',
                        help='address to bind (default 127.0.0.1; use 0.0.0.0 to accept '
                             'connections from off the machine)')
        ap.add_argument('--port', type=int, default=8099, help='port to bind (default 8099)')
        ap.add_argument('--delay', type=int, default=300,
                        help='milliseconds to sleep before each response (default 300). This '
                             'is what keeps concurrent requests concurrent; 0 disables it.')
        ap.add_argument('--log', default='soak-httpd.log',
                        help='file to append one line per request to (default soak-httpd.log '
                             'in the current directory)')
        args = ap.parse_args(argv)

    directory = os.path.abspath(args.directory)
    if not os.path.isdir(directory):
        ap.error('not a directory: ' + directory)
    # Resolved BEFORE the chdir below, so a relative --log means what the caller typed.
    log_path = os.path.abspath(args.log)

    STATE['delay_ms'] = args.delay
    STATE['started'] = time.time()
    STATE['log'] = open(log_path, 'a')
    STATE['log'].write('[httpd] start %s dir=%s bind=%s:%d delay=%dms\n'
                       % (time.strftime('%Y-%m-%d %H:%M:%S'), directory,
                          args.host, args.port, args.delay))
    STATE['log'].flush()

    # SimpleHTTPRequestHandler serves from the process's working directory on both 2.7 and
    # 3.x. The `directory=` constructor argument would be tidier but is 3.7 and later, and
    # the television has neither.
    os.chdir(directory)

    install_signal_handlers()

    server = Server((args.host, args.port), Handler)
    count = len([n for n in os.listdir(directory) if n.endswith('.png')])
    print('[httpd] serving %d png(s) from %s' % (count, directory))
    print('[httpd] http://%s:%d/  delay=%dms log=%s' % (args.host, args.port,
                                                        args.delay, log_path))
    print('[httpd] SIGTERM or ^C writes the summary')
    sys.stdout.flush()
    try:
        server.serve_forever()
    finally:
        write_summary('serve_forever returned')
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
