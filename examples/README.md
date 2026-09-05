# Examples

Twenty-five apps, grouped by what they are for rather than by name. Each is a real bundle:
`npx react-native bundle --platform webos --entry-file examples/<group>/<name>/index.js
--dev false --bundle-output /tmp/b.js`, and CI bundles every one of them on every push.

| group | what it answers |
| --- | --- |
| `apps/` | whole applications - `basic` (the one the build packages), `navigation` (react-navigation), `official` (React Native's own new-app screen) |
| `focus/` | the remote. `focus` is what a focused control should *look* like; `tvapi` is how focus *moves* - `nextFocus*`, `trapFocus*`, `hasTVPreferredFocus`, `useTVEventHandler` |
| `rendering/` | what the renderer can draw: `blend`, `blur`, `border`, `clip`, `iso`, `outline` |
| `defaults/` | what a control looks like with nothing set - `bare`, `alert`, and `compare`, a side-by-side against Enact/Limestone |
| `conformance/` | `surface` walks React Native's public API and reports what works on a television; `rntester` runs React Native's own gallery, and needs a checkout beside this repo |
| `text/` | `richtext` - nested `<Text>`, weights, alignment |
| `media/` | `video` - the hardware plane behind the app |

`apps/basic` is the one the build packages as `rn-example`, so it is the one that has to
keep working: `cmake --build build --target rn-example-ipk`.

`focus/tvapi` is written so that geometry and the focus props DISAGREE - "first" names
"third" as its `nextFocusRight`, and the row traps rightward with a reachable button just
outside it. That is deliberate: an example where the prop and the geometry agree cannot
tell a working implementation from one that ignores the prop entirely.
