#!/usr/bin/env python3
"""
The diff table: our controls against Limestone's, measured off two captures of the same
television panel.

This is the half of the comparison that reading Limestone's LESS could not do. It found
three geometry errors the variables alone did not reveal, because a control's rendered size
is its padding and its font and its border together and the variables only give you one of
those at a time.

    python3 measure.py <ours.png> <limestone.png>

Both captures must be of the SAME panel through the same path - same resolution, same
scaling, same encoding - which is what makes the numbers comparable at all.

SCALE IS DERIVED, not assumed. The original rig captured 960x540 JPEGs through
luna://com.webos.service.capture, and the row bands were written in those coordinates. That
service does not exist on webOS 3.4.0, and `ares-do screenshot` - which does work there -
gives a full-resolution PNG instead. Two capture paths with a factor of two between them is
exactly the kind of thing that silently halves every number in the table, so the rows below
are in APP coordinates and the scale comes from the image's own height.

THE ROW BANDS ARE COUPLED to the two apps' layouts - examples/defaults/compare on our side
and enact/App.js on theirs, which are written to put the same four controls at the same four
offsets. Change either layout and these must change with it.
"""
import sys

try:
    from PIL import Image
except ImportError:
    sys.exit("needs Pillow: pip install Pillow")

# In app coordinates, 1920x1080. Each band holds exactly one control.
ROWS = {
    'Button': (170, 264),
    'Switch': (290, 380),
    'Spinner': (400, 510),
    'Input': (516, 630),
}
# The background both apps paint. A pixel far enough from it is the control.
BG = (17, 17, 17)
# The label column ends here; measuring from x=0 would measure the label instead.
X_FROM, X_TO = 380, 1800
APP_HEIGHT = 1080


def boxes(path):
    """The bounding box of whatever is drawn in each row band, in APP pixels."""
    image = Image.open(path).convert('RGB')
    pixels = image.load()
    width, height = image.size
    # 1080 -> 1, 540 -> 2. Nothing else is expected, and a surprise is worth saying out loud
    # rather than quietly measuring the wrong rows.
    scale = APP_HEIGHT / float(height)
    if abs(scale - round(scale)) > 0.01:
        print('warning: %s is %dx%d, which is not a whole fraction of 1080 - the row bands '
              'will not line up' % (path, width, height), file=sys.stderr)

    found = {}
    for name, (top, bottom) in ROWS.items():
        y0, y1 = int(top / scale), int(bottom / scale)
        x0, x1 = int(X_FROM / scale), min(int(X_TO / scale), width)
        min_x = min_y = 10 ** 9
        max_x = max_y = -1
        for y in range(max(0, y0), min(height, y1)):
            for x in range(max(0, x0), x1):
                r, g, b = pixels[x, y]
                if abs(r - BG[0]) + abs(g - BG[1]) + abs(b - BG[2]) > 30:
                    min_x, max_x = min(min_x, x), max(max_x, x)
                    min_y, max_y = min(min_y, y), max(max_y, y)
        if max_x < 0:
            found[name] = None
        else:
            found[name] = (int(round((max_x - min_x + 1) * scale)),
                           int(round((max_y - min_y + 1) * scale)))
    return found


def main():
    if len(sys.argv) != 3:
        sys.exit('usage: measure.py <ours.png> <limestone.png>')
    ours, theirs = boxes(sys.argv[1]), boxes(sys.argv[2])
    print('%-9s %-18s %-18s %s' % ('control', 'ours (w x h)', 'Limestone', 'delta'))
    for name in ROWS:
        a, b = ours[name], theirs[name]
        if not a or not b:
            print('%-9s %-18s %-18s' % (name, a or 'missing', b or 'missing'))
            continue
        print('%-9s %-18s %-18s w %+d  h %+d' %
              (name, '%d x %d' % a, '%d x %d' % b, a[0] - b[0], a[1] - b[1]))


if __name__ == '__main__':
    main()
