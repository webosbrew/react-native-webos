# Comparing this port against Limestone, on the same television

The defaults in `platform/WebOSDefaults.h` and `js/theme.webos.js` are read out of
[Limestone](https://github.com/enactjs/limestone), LG's own Enact theme. Reading its LESS
gets most of the way, and it is what most of those numbers came from — but a control's
rendered size is its padding and its font and its border together, and the variables give
you one of those at a time. Three geometry errors survived a careful read of the variables
and were found only by putting the two side by side on the same panel.

This is that rig. It is deliberately small: two apps that draw the same four controls at the
same four offsets, a script that rebuilds either side and captures it, and a script that
prints the difference.

## What is here, and what is not

| | |
|---|---|
| `cycle.sh` | Rebuild one side, run it on the set, capture a PNG. |
| `measure.py` | The diff table, from two captures. |
| `enact/App.js` | The Limestone side's own source — ours, 48 lines, mirrors `examples/defaults/compare`. |
| `enact/appinfo.json` | Its webOS metadata. |

Not here: the scaffolded Enact project around `App.js`, and its 107 MB of `node_modules`.
Scaffolding is one command and vendoring someone else's template into this repository buys
nothing.

Our side is `examples/defaults/compare`, which is a normal example and lives with the others.

## Once, to create the Limestone side

```sh
npx @enact/cli create -t limestone enact-app     # the scaffold
cd enact-app && npm install
cp <this dir>/enact/App.js src/App/App.js         # replace the template's app with ours
```

`cycle.sh enact` looks for it at `tools/limestone-compare/.work/enact-app`, or wherever
`ENACT_APP` points.

## Each turn

```sh
export ARES_DEVICE=up7560          # an ares device NAME, never an address
./cycle.sh rn    -o rn.png
./cycle.sh enact -o enact.png
python3 measure.py rn.png enact.png
```

```
control   ours (w x h)       Limestone          delta
Button    472 x 82           470 x 76           w +2  h +6
Switch    62 x 40            64 x 34            w -2  h +6
Spinner   72 x 72            72 x 72            w +0  h +0
Input     306 x 68           600 x 68           w -294  h +0
```

That table is the one this rig last produced. The Input difference is deliberate: ours is
content-driven with a floor of ten characters of its own font, Limestone's is a fixed 600,
and a 600px minimum would fight every flex layout an app writes - a React Native input takes
its width from the layout around it. That is where it stands rather than a decision taken:
the leaning is to keep ours, and the question is still open.

## Things worth knowing before trusting a number

**Both sides must be captured the same way.** The table is only meaningful because every
other variable is held: same panel, same scaling, same capture path. A desktop screenshot of
one side against a photograph of the other measures the difference between two capture
paths.

**The capture path changed.** The original rig used
`luna://com.webos.service.capture/executeOneShot`, which gives a 960x540 JPEG and **does not
exist on webOS 3.4.0**. `cycle.sh` uses `ares-do screenshot`, which works there and gives a
full-resolution PNG. `measure.py` derives the scale from the image's own height rather than
assuming either, because a factor of two between capture paths would otherwise halve every
number in the table without saying anything.

**The row bands are coupled to both layouts.** `measure.py`'s `ROWS` are y ranges in app
coordinates, chosen so each band holds exactly one control. Change either app's layout and
they must change with it, or a band will measure the wrong control — or nothing, and report
it as missing.

**`cycle.sh rn` replaces the bundle in place** rather than reinstalling, because this loop is
run many times and an install is slow. It moves `bundle.webos.hbc` aside first: the runtime
prefers bytecode and would otherwise keep running the old one, which looks exactly like a
change that did nothing.

**It leaves an app on the television.** `org.webosbrew.enact.sample`, harmless and useful if
the comparison is repeated. `ares-install --remove org.webosbrew.enact.sample` if not.
