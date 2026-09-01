/*
 * Loading the bundle from Metro instead of from the ipk.
 *
 * The difference this makes is the whole development loop: a packaged bundle costs a
 * rebuild, a repackage, an install and a launch - about ninety seconds - for every changed
 * line, while a served one costs a keystroke.
 *
 * Everything else follows from the URL. React Native decides whether it is talking to a
 * dev server by looking at `SourceCode.scriptURL` and checking whether it starts with
 * http, and from that one fact it enables Fast Refresh, the reload command, and asset
 * loading over the network. So the platform's only job is to fetch the bundle and then
 * tell the truth about where it came from.
 */
#pragma once

#include <folly/dynamic.h>

#include <string>

namespace facebook::react::webos {

// Whether a `devServer` launch parameter may be honoured by a binary that lives in
// `applicationDirPath`. True only under /media/developer/apps - where ares-install puts an
// ipk, and where nothing but a set in developer mode has anything at all.
//
// The gate exists because a launch parameter is attacker-reachable and a bundle is not
// data: anything that can drive SAM on a set - another app, the service bus, a leftover
// developer session - can name a host, and app/main.cpp:280 tries the served bundle
// *before* the packaged one, so whatever that host answers with runs with the whole of
// JSI behind it: networking, luna calls, the image loader. Issue #55 has the chain.
//
// It cannot be a build-type gate. This repository ships one runtime binary
// (scripts/package-webos.js copies a prebuilt runtime/ into every ipk - see README's "No
// NDK, no CMake, no Hermes"), and developers and end users receive the same bytes, so
// #ifdef NDEBUG would either take Fast Refresh away from every developer or protect
// nobody. Where the binary is installed is the one thing that still differs at runtime:
// a developer-mode install is exactly the audience this feature is for.
//
// Takes the directory rather than reading QCoreApplication::applicationDirPath() itself so
// the rule can be exercised off a television: applicationFilePath() resolves
// /proc/self/exe on Linux, so a test cannot pretend to be installed somewhere it is not.
bool devServerParameterAllowed(const std::string &applicationDirPath);

// Where the bundle should come from. Returns an http URL when a dev server was named -
// through the `devServer` launch parameter or the RN_WEBOS_DEV_SERVER environment variable -
// and an empty string otherwise, meaning "use the packaged bundle".
//
//   ares-do launch org.webosbrew.rn.example -p devServer=192.168.1.10:8081
//
// The launch parameter is honoured only for a developer-mode install, per
// devServerParameterAllowed() above; the environment variable is honoured everywhere,
// because an environment is inherited from whoever started the process and a SAM launch
// payload cannot set one. On the host target that variable is the whole point - it is a
// developer's own machine, with no SAM and no launch parameters to gate on.
std::string devServerBundleUrl(const folly::dynamic &launchParameters);

// Whether the app was asked to turn Fast Refresh on. Off unless a launch parameter says
// otherwise, because it does not work yet - see enableFastRefresh().
//
//   ares-do launch <appid> -p devServer=127.0.0.1:8081 -p fastRefresh=true
bool fastRefreshRequested(const folly::dynamic &launchParameters);

// The host and port out of a bundle URL, which is what HMRClient.setup wants - it builds
// its own WebSocket URL rather than taking one.
void splitBundleUrl(const std::string &url, std::string &host, int &port);

// Fetches a URL and returns its body. Blocking, because this happens once at startup
// before there is an event loop to be responsive to. `error` is set when it fails.
std::string fetchBundle(const std::string &url, std::string &error);

}  // namespace facebook::react::webos
