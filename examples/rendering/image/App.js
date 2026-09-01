/*
 * Every spelling of "show me this image", side by side.
 *
 * <Image> has more surface than any other component in React Native: three ways to name a
 * source (`source`, `src`, `srcSet`), two ways to size it (style, or `width`/`height` as
 * props), two ways to fit it (`resizeMode`, or `objectFit` in the style), and a handful of
 * props that only do something in combination. Issue #24 was that most of them rendered an
 * EMPTY BOX - no image, no onError, nothing in the log - because js/Image.webos.js read
 * `source` and nothing else, so every other spelling fell through to a native component
 * with no field for it. Silence is the worst possible failure here: an app written against
 * current React Native documentation showed nothing and had no way to find out why.
 *
 * So this grid is arranged to be MEASURED, not just looked at. Every cell is at a computed
 * absolute position, every image is a flat colour or a pattern with unmistakable corners,
 * and the background is a colour no image contains - so "did this render" is a question a
 * script with PIL can answer by sampling one pixel, and "did it render THE RIGHT WAY" is
 * answered by sampling two.
 *
 * The images are data: uris rather than files, so this example depends on nothing but
 * itself - no dev server, no assets tree, no packager. They are a few dozen bytes each.
 */
import React from 'react';
import {Image, ImageBackground, Text, View} from 'react-native';

// 16x16, four quadrants: red top-left, green top-right, blue bottom-left, yellow
// bottom-right. Which corner is where is the whole point - it is how a crop, a letterbox
// and a tile are told apart.
const QUAD =
    'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAABAAAAAQCAYAAAAf8/9hAAAALklEQVR42mP87+DwnwEPcFyggE+agYmBQjBqwGAwgCXQYj9eBfs/OI4G4vA3AACbYAbZLwvO2gAAAABJRU5ErkJggg==';
// 32x8, teal with a white left edge. Four to one, so a square box shows the difference
// between contain (letterboxed, background above and below) and cover (filled, cropped).
const WIDE =
    'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAACAAAAAICAYAAACYhf2vAAAAH0lEQVR42mP8////f8aNGxkGCjAxDDAYdcCoA0YdAAC5gwVvSKenQgAAAABJRU5ErkJggg==';
// 12x12, a 4px magenta border around a cyan middle - a nine-slice in miniature. With
// capInsets={4} the border keeps its 4px; without it, stretching to 120 wide makes the
// border 40px wide, which is exactly the bug capInsets exists to avoid.
const NINE =
    'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAwAAAAMCAYAAABWdVznAAAAKUlEQVR42mP8z3DiPwMJgImBREB7DSzoAox3zFH4/1VODnY/MA6DeAAA09YIpaesHq8AAAAASUVORK5CYII=';
// 8x8, purple with a white top-left quarter. Tiled, the white squares make a grid that is
// obviously repeated rather than obviously stretched.
const TILE =
    'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAgAAAAICAYAAADED76LAAAAJElEQVR42mP8////fwYk0Oh4F5nLwMRAAFCugAXdTupbQVABAH1kB0zhaAcrAAAAAElFTkSuQmCC';
// Solid red and solid green, 8x8. srcSet offers both and the renderer picks by scale, so
// on a 1x panel this cell must come out RED. Green means the 2x source was drawn.
const ONE_X =
    'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAgAAAAICAYAAADED76LAAAAFklEQVR42mN8ZmPznwEPYGIgAIaHAgBzQAJtSfZ3hwAAAABJRU5ErkJggg==';
const TWO_X =
    'data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAgAAAAICAYAAADED76LAAAAFklEQVR42mO0eWbznwEPYGIgAIaHAgBylgJtioRkYQAAAABJRU5ErkJggg==';

// A url that resolves to nothing. Loopback rather than a real host so the failure is
// immediate and offline: defaultSource is what should be on screen afterwards.
const BROKEN = 'http://127.0.0.1:1/does-not-exist.png';

// The grid. Absolute positions rather than flex wrapping, because the point of this file
// is that a script can sample cell N without re-deriving a layout algorithm: cell N is at
// ORIGIN + (N % COLUMNS, N / COLUMNS) * CELL, and its image box starts in its top-left
// corner. BOX is the size every cell that states a size uses.
const COLUMNS = 7;
const CELL = {width: 178, height: 148};
const ORIGIN = {x: 16, y: 44};
const BOX = {width: 120, height: 80};

function Cell({index, label, children}) {
    return (
        <View
            style={{
                position: 'absolute',
                left: ORIGIN.x + (index % COLUMNS) * CELL.width,
                top: ORIGIN.y + Math.floor(index / COLUMNS) * CELL.height,
                width: CELL.width - 12,
            }}>
            {/* Fixed height whatever the image does, so the labels line up and a cell that
                draws nothing still occupies its slot rather than collapsing. */}
            <View style={{height: BOX.height + 4}}>{children}</View>
            <Text style={{color: '#9aa4b2', fontSize: 12, lineHeight: 15}}>{label}</Text>
        </View>
    );
}

export default function App() {
    return (
        <View style={{flex: 1, backgroundColor: '#14141a'}}>
            <Text style={{color: '#e6edf3', fontSize: 18, marginLeft: 16, marginTop: 12}}>
                &lt;Image&gt;: every source spelling, every fit
            </Text>

            {/* 0-3: the four ways to name a source. All four draw the same picture, which
                is the assertion - three of them drew nothing at all before issue #24. */}
            <Cell index={0} label="source={{uri}}">
                <Image source={{uri: QUAD}} style={BOX} />
            </Cell>
            <Cell index={1} label="src={uri}">
                <Image src={QUAD} style={BOX} />
            </Cell>
            <Cell index={2} label={'srcSet 1x red / 2x green\n(1x panel: red)'}>
                <Image srcSet={`${ONE_X} 1x, ${TWO_X} 2x`} style={BOX} />
            </Cell>
            <Cell index={3} label={'source={[{uri, width, height}]}\nno style: size from the source'}>
                <Image source={[{uri: QUAD, width: BOX.width, height: BOX.height}]} />
            </Cell>

            {/* Everything from here down names its image with `source`, on purpose: cells
                1, 2 and 17 are where the OTHER spellings are under test, and a cell that
                varied two things at once could not say which of them it was measuring. */}

            {/* 4-5: size without a style. The width/height PROPS are the web spelling and
                are React Native's since 0.71; a source that carries its own size is the
                older one. Neither reached layout before. */}
            <Cell index={4} label={'width/height props\nno style: 80x40'}>
                <Image source={{uri: QUAD}} width={80} height={40} />
            </Cell>
            <Cell index={5} label={'source={{uri, width, height}}\nno style'}>
                <Image source={{uri: QUAD, width: 80, height: 40}} />
            </Cell>

            {/* 6-7: objectFit is the CSS spelling of resizeMode and lives in the style.
                The wide image in a square-ish box makes the two visibly different: contain
                letterboxes, so the background shows above and below. */}
            <Cell index={6} label={'style objectFit: contain\n(letterboxed)'}>
                <Image source={{uri: WIDE}} style={{...BOX, objectFit: 'contain'}} />
            </Cell>
            <Cell index={7} label="style objectFit: cover">
                <Image source={{uri: WIDE}} style={{...BOX, objectFit: 'cover'}} />
            </Cell>

            {/* 8-10: the resize modes that used to fall through to a stretch. */}
            <Cell index={8} label={'resizeMode="repeat"\n(tiled 8x8)'}>
                <Image source={{uri: TILE}} style={BOX} resizeMode="repeat" />
            </Cell>
            <Cell index={9} label={'resizeMode="none"\n16x16 at its own size, top-left'}>
                <Image source={{uri: QUAD}} style={BOX} resizeMode="none" />
            </Cell>
            <Cell index={10} label={'resizeMode="center"\n(control)'}>
                <Image source={{uri: QUAD}} style={BOX} resizeMode="center" />
            </Cell>

            {/* 11-12: capInsets, and the same image without it. The pair is the point: the
                border is 4px in one and 40px in the other. */}
            <Cell index={11} label={'capInsets={4}\nborder stays 4px'}>
                <Image
                    source={{uri: NINE}}
                    style={BOX}
                    capInsets={{top: 4, left: 4, bottom: 4, right: 4}}
                />
            </Cell>
            <Cell index={12} label={'no capInsets (control)\nborder stretches to 40px'}>
                <Image source={{uri: NINE}} style={BOX} resizeMode="stretch" />
            </Cell>

            {/* 13-16: the four that already worked, kept here so a change that breaks one
                shows up in the same photograph as the change that fixed the others. */}
            <Cell index={13} label="tintColor prop">
                <Image source={{uri: QUAD}} style={BOX} tintColor="#ff8800" />
            </Cell>
            <Cell index={14} label="style tintColor">
                <Image source={{uri: QUAD}} style={{...BOX, tintColor: '#00c2ff'}} />
            </Cell>
            <Cell index={15} label={'defaultSource\nafter a failed load'}>
                <Image source={{uri: BROKEN}} defaultSource={{uri: QUAD}} style={BOX} />
            </Cell>
            <Cell index={16} label={'<ImageBackground imageStyle>\nwith a child on top'}>
                <ImageBackground
                    source={{uri: QUAD}}
                    style={BOX}
                    imageStyle={{opacity: 0.45}}>
                    <Text style={{color: '#fff', fontSize: 13, margin: 6}}>child</Text>
                </ImageBackground>
            </Cell>

            {/* 17: the web props that carry no picture of their own. alt becomes the
                accessibility label, crossOrigin becomes a request header - neither is
                visible, so the assertion is only that the image still draws with them on. */}
            <Cell index={17} label={'alt + crossOrigin\n(header on the request)'}>
                <Image src={QUAD} alt="four quadrants" crossOrigin="use-credentials" style={BOX} />
            </Cell>
        </View>
    );
}
