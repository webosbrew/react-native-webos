// What `require('@webosbrew/react-native-webos')` gets, and why the package has a root at
// all.
//
// Not index.js: that is the entry Metro serves as /index.bundle for a dev server started in
// this checkout, it imports the example app, and it is deliberately not published - it is
// absent from `files`. A published root has to be a file a consumer can actually load, so it
// is this one.
//
// Before this the package resolved to nothing (#62): no `main`, no `exports`, and no
// index.js in the tarball either, so `require('@webosbrew/react-native-webos')` was
// MODULE_NOT_FOUND. That is what a missing dependency looks like, not what a package with no
// root looks like, and anything that probes a package by requiring it read it as a broken
// install.
//
// What the root gives is the platform's Node-visible API, which is its Metro half:
// `withWebOS` is the first thing an app calls, and it is the only part of this package that
// is a function rather than a file to be read. Everything else it carries is read BY PATH
// rather than imported - the runtimes by scripts/package-webos.js, include/ and cmake/ by a
// module author's CMake, patches/ by the prepare script - and reading a file never goes
// through Node's resolver.
//
// That distinction is what the `exports` map in package.json is for. `files` says what
// ships; `exports` says what may be imported BY NAME, and it is a much smaller set. A path
// that is in the tarball but not in the map is still there to be read - it is just not
// something to write an import against, which is the whole point of declaring it.
//
// The map spells the modules an app IMPORTS the way an app writes them - extensionless, and
// for the platform-suffixed files under js/ both the bare and the `.webos` form, because
// Metro resolves both today and dropping either would break an app for no reason.
// metro-config carries its extension as well because an app's metro.config.js is loaded by
// plain Node, where a subpath missing from the map is a hard error rather than Metro's
// warn-and-fall-back. The rest are listed under their own filenames, because a filename is
// what they are: react-native.config.js, the two public headers, NativeModule.cmake, and
// package.json, which is how anything finds the package's directory.
//
// Those last four are read from disk rather than required, so `exports` cannot enforce
// anything about them - a module author's CMake takes a path and opens it. They are here to
// say which files that author may build against, and so that `require.resolve` can be asked
// for one instead of a path into node_modules being written out by hand.
//
// What js/ does NOT list is the twenty shims metro-config.js redirects React Native's own
// module paths to. Metro reaches those by absolute path, which never goes through `exports`,
// so an app gets them the only way it should: by importing the React Native module they
// stand in for.
module.exports = require('./metro-config');
