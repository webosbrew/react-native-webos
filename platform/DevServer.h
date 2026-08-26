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

// Where the bundle should come from. Returns an http URL when a dev server was named -
// through the `devServer` launch parameter or the RN_WEBOS_DEV_SERVER environment variable -
// and an empty string otherwise, meaning "use the packaged bundle".
//
//   ares-do launch org.webosbrew.rn.example -p devServer=192.168.1.10:8081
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
