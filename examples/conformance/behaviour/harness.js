/**
 * A tiny assertion harness whose failures are BUILD failures.
 *
 * It needs no runner and no reporting protocol: rn-host's --smoke already exits non-zero if
 * JavaScript reported an error, and React Native's console.error goes to
 * ReactHost::jsErrorCount through nativeLoggingHook. So a failed assertion is simply a
 * console.error, and the check that already runs in CI turns it into a red build.
 *
 * Everything here waits for a CONDITION rather than sleeping for a guessed interval. That is
 * not fastidiousness: the investigation that produced these tests twice reported a working
 * feature as broken because a probe fired 1.5 seconds in, before a list had measured itself.
 * A flaky test that cries wolf is worse than no test, because it teaches people to ignore it.
 */
const results = [];

export function check(name, fn) {
  results.push(
    Promise.resolve()
      .then(fn)
      .then(detail => ({name, ok: true, detail}))
      .catch(error => ({name, ok: false, detail: String(error && error.message ? error.message : error)})),
  );
}

// Resolves when `predicate()` returns something truthy, or rejects at the deadline. The
// value it returned is passed on, so a test can assert on it.
export function eventually(predicate, {timeout = 6000, every = 50, what = 'condition'} = {}) {
  return new Promise((resolve, reject) => {
    const deadline = Date.now() + timeout;
    const tick = () => {
      let value;
      try {
        value = predicate();
      } catch (error) {
        reject(error);
        return;
      }
      if (value) {
        resolve(value);
        return;
      }
      if (Date.now() > deadline) {
        reject(new Error(`timed out after ${timeout}ms waiting for ${what}`));
        return;
      }
      setTimeout(tick, every);
    };
    tick();
  });
}

export function is(actual, expected, what) {
  if (actual !== expected) {
    throw new Error(`${what}: expected ${expected}, got ${actual}`);
  }
  return `${what} = ${actual}`;
}

export function near(actual, expected, tolerance, what) {
  if (Math.abs(actual - expected) > tolerance) {
    throw new Error(`${what}: expected ${expected} +-${tolerance}, got ${actual}`);
  }
  return `${what} = ${actual}`;
}

// Called once every check has been registered. Prints one line per test and, if anything
// failed, a console.error per failure - which is what makes the build red.
export function report() {
  Promise.all(results).then(all => {
    const failed = all.filter(r => !r.ok);
    for (const r of all) {
      console.log(`${r.ok ? 'pass' : 'FAIL'}  ${r.name}${r.detail ? '  (' + r.detail + ')' : ''}`);
    }
    console.log(`conformance: ${all.length - failed.length}/${all.length} passed`);
    for (const r of failed) {
      console.error(`conformance FAILED: ${r.name}: ${r.detail}`);
    }
  });
}
