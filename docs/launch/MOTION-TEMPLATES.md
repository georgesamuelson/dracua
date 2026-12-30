# Dracua Deterministic Motion Templates (`#22`)

> **Off-repo execution:** Render all compositions locally inside `~/Movies/Dracua promo/` only after George
> approves the initial sample cut (one card, one 8 to 12 s clip, and one thumbnail mock). Zero external
> CDNs, zero pure white, zero flashing, zero draft font files, and zero redrawn wolf vectors.

## 1. Locked v3 Design Tokens (Zero External CDNs)

Share one immutable token object across Remotion compositions, HTML5 Canvas renderers, and
`special-attraction/studio` Python scripts:

```json
{
  "palette": {
    "obsidian": "#0A0A0C",
    "surface": "#171418",
    "inset": "#100E12",
    "ivory": "#F4E9D4",
    "bone": "#D7C5A4",
    "ash": "#AAA49D",
    "crimson": "#D40828",
    "lit_crimson": "#E0263F",
    "gold": "#B08A46",
    "gilt": "#D2B66F",
    "glow_rgba": "rgba(212, 8, 40, 0.18)"
  },
  "rgb": {
    "ivory": [244, 233, 212],
    "crimson": [212, 8, 40],
    "lit_crimson": [224, 38, 63]
  },
  "fonts": {
    "big_words": "League Gothic",
    "captions": "Inter Bold",
    "labels": "Inter Medium",
    "small_tracking_em": 0.17,
    "external_cdn_allowed": false,
    "draft_font_file_allowed": false
  },
  "motion": {
    "flashing_allowed": false,
    "flash_frames": 0,
    "max_hit_shake_frames": 6,
    "max_hit_shake_px": 5,
    "screenmail_badge_allowed": false
  }
}
```

## 2. Canvas Presets & Safe-Zone Pixel Geometry

| Preset ID | Dimensions | FPS | Safe Inner Box (`x, y, w, h`) | Caption Band (`y_min..y_max`, font size) | Ending Asset (`~/Movies/Dracua promo/brand/`) |
|---|---|---|---|---|---|
| `Wide1920x1080` | `1920x1080` | `30` or `60` | `96, 72, 1728, 936` | `920..1005 px`, `82 px` Inter Bold (or beside round camera) | `Wide B - website.png` + `Wide question card` |
| `Tall1080x1920` | `1080x1920` | `30` or `60` | `72, 154, 774, 1267` (clears top 8%, bottom 26%, lower-right 15%) | `1300..1395 px`, `76 px` Inter Bold (`70 px` tight, `57 px` min) | `Tall B - website.png` (no question card) |
| `Card1200x630` | `1200x630` | Static | `64, 52, 1072, 526` (bottom-right `240x110` clear) | N/A (`168 px` readability check required) | Lowercase `georgesamuelson.com` raster |
| `Card1080x1080` | `1080x1080` | Static | `72, 72, 936, 936` (bottom-right `220x110` clear) | N/A (`168 px` readability check required) | Lowercase `georgesamuelson.com` raster |

## 3. Deterministic JSON Beat Schema

Every milestone cut compiles from a single deterministic beat JSON file validated before render. A renderer
must **fail closed** if any invariant below is broken:

1. **Zero pure white:** Reject any color matching `#fff`, `#ffffff`, `rgb(255,255,255)`, or `white`.
2. **Zero flashing:** Reject any beat with strobe/blink opacity oscillation or `flash_frames > 0`.
3. **Big phrase vs. caption mutual exclusion:** For every frame `f`, either `big_phrase` is active or
   `caption` is active, never both.
4. **Big phrase word cap:** `big_phrase.text` contains at most 2 words, rendered uppercase inside the safe
   inner box even at peak shake offset (`<= 5 px`).
5. **Caption line cap:** Each caption window holds 3 to 5 words (`<= 1` line), with exactly one active
   `lit_index` colored `#E0263F` and all other words colored `#F4E9D4`.
6. **Wolf immutability:** `ending.wolf_asset` loads a finished off-repo PNG at native aspect ratio (scale
   uniform only; zero tint, zero CSS filter recolor, and zero SVG redraw).

```json
{
  "schema": "dracua.promo.timeline.v1",
  "milestone": "M1",
  "issue": "DRC-37",
  "preset": "Tall1080x1920",
  "fps": 60,
  "audio": {
    "music_track": null,
    "target_lufs": -16.0,
    "max_true_peak_db": -1.5,
    "max_big_hits": 2
  },
  "beats": [
    {
      "id": "b1-ax-press-setup",
      "start_ms": 0,
      "end_ms": 3500,
      "mode": "caption",
      "visual": {
        "kind": "cropped_recording",
        "source": "clips/m1-textedit-ax-press.mov",
        "crop_norm": [0.18, 0.14, 0.64, 0.56],
        "zoom_from": 1.0,
        "zoom_to": 1.06,
        "glow_behind_visual": true,
        "screenmail_badge": false
      },
      "caption": {
        "lines": [
          {
            "start_ms": 0,
            "end_ms": 1700,
            "words": ["Your", "AI", "agent", "clicks", "behind"],
            "word_timings_ms": [0, 320, 620, 980, 1340]
          },
          {
            "start_ms": 1700,
            "end_ms": 3500,
            "words": ["without", "touching", "your", "cursor."],
            "word_timings_ms": [1700, 2120, 2580, 2940]
          }
        ]
      },
      "big_phrase": null,
      "sfx": null
    },
    {
      "id": "b1-confirmed-hit",
      "start_ms": 3500,
      "end_ms": 4500,
      "mode": "big_phrase",
      "visual": {
        "kind": "plain_obsidian",
        "glow_behind_visual": false,
        "screenmail_badge": false
      },
      "caption": null,
      "big_phrase": {
        "text": "CONFIRMED.",
        "accent": "crimson",
        "shake_frames": 4,
        "shake_px": 4
      },
      "sfx": {
        "stem": "audio/Trailer hit.wav",
        "is_big_hit": true,
        "fade_out_ms": 650
      }
    }
  ],
  "ending": {
    "variant": "tall_b",
    "question_card_ms": 0,
    "eyes_stare_ms": 750,
    "eyes_blink": false,
    "signoff_audio": null,
    "growl_stem": "audio/Wolf - quick growl.wav",
    "growl_offset_ms": 750,
    "logo_card_asset": "brand/Tall B - website.png",
    "logo_hold_ms": 1800,
    "black_gap_frames": 0
  }
}
```

## 4. Scene Timing & Transition Curves

### Standard Shot Transitions (Zero Flashing)

- **Scene cut:** Clean 1-frame cut on spoken clause boundary, or gentle `180 ms` cubic-out cross-fade
  (`easeOutCubic`). Never flash white or crimson frames between cuts.
- **Proof zoom:** Slow continuous push-in (`1.00 -> 1.06` over `4–6 s` using linear or gentle ease-out
  motion) focused strictly on the active terminal output, JSON key, or UI target.
- **Big-phrase slam:** Scale `1.12 -> 1.00` over `100 ms` (`6` frames at 60 fps), optional damped horizontal
  micro-shake (`<= 5 px`, `<= 6` frames) only when `sfx.is_big_hit === true`, then steady hold on plain
  `#0A0A0C` with zero glow.
- **Voice exit before breath:** Fade George's camera circle (`140 ms` linear opacity `1 -> 0`) immediately
  after his final syllable so big words or the ending can hold cleanly on obsidian.

### Ending Frame Math (60 fps)

- **Tall B (`1080x1920` shorts):**
  - Frames `0..44` (`750 ms`): `wolf-eyes` stare on `#0A0A0C`, zero blink.
  - Frame `45` (`750 ms`): Trigger `Wolf - quick growl.wav` and zero-gap slam into `Tall B - website.png`.
  - Frames `45..152` (`1,800 ms`): Hold `Tall B - website.png` cleanly to end frame. Total ending: `2,550 ms`.
- **Wide B (`1920x1080` full videos):**
  - `0..2,000 ms`: Hold Wide question card (`WHAT SHOULD WE MAKE QUIT NEXT?`).
  - `2,000 ms..T_signoff_end`: Open wolf eyes with slow blink timed to George's spoken sign-off; fade audio
    breath cleanly at `T_signoff_end`.
  - `T_signoff_end..T_signoff_end + 3,000 ms`: Trigger `Wolf - quick growl.wav` with peak slam aligned at
    `+550 ms`, zero black gap into `Wide B - website.png`, hold `3,000 ms`.

## 5. HTML5 Canvas / Remotion Pure-Local Renderer Skeleton

Use this deterministic frame helper in local off-repo Remotion (`<Composition>`) or headless HTML5 Canvas
scripts (no remote fonts, no external scripts):

```javascript
export const V3_THEME = Object.freeze({
  bg: '#0A0A0C',
  surface: '#171418',
  inset: '#100E12',
  ivory: '#F4E9D4',
  bone: '#D7C5A4',
  ash: '#AAA49D',
  crimson: '#D40828',
  litCrimson: '#E0263F',
  gold: '#B08A46',
  gilt: '#D2B66F',
});

export function assertTimelineInvariants(spec) {
  const raw = JSON.stringify(spec);
  if (/#(?:fff|ffffff)\b|rgba?\(\s*255\s*,\s*255\s*,\s*255\b/i.test(raw)) {
    throw new Error('Pure white is forbidden; use warm ivory #F4E9D4.');
  }
  let bigHits = 0;
  for (const beat of spec.beats) {
    if (beat.caption && beat.big_phrase) {
      throw new Error(`Beat ${beat.id}: caption and big_phrase are mutually exclusive.`);
    }
    if (beat.big_phrase) {
      const words = beat.big_phrase.text.trim().split(/\s+/).filter(Boolean);
      if (words.length > 2) {
        throw new Error(`Beat ${beat.id}: big_phrase exceeds 2-word maximum.`);
      }
      if ((beat.big_phrase.shake_frames ?? 0) > 6) {
        throw new Error(`Beat ${beat.id}: shake_frames exceeds 6-frame cap.`);
      }
    }
    if (beat.visual?.screenmail_badge) {
      throw new Error(`Beat ${beat.id}: Screenmail badge is forbidden in dracua promos.`);
    }
    if (beat.sfx?.is_big_hit) bigHits += 1;
  }
  if (bigHits > (spec.audio?.max_big_hits ?? 2)) {
    throw new Error(`Big hit count (${bigHits}) exceeds cap (${spec.audio?.max_big_hits ?? 2}).`);
  }
  if (spec.audio?.music_track !== null) {
    throw new Error('Background music is forbidden in dracua promos.');
  }
  if ((spec.ending?.black_gap_frames ?? 0) !== 0) {
    throw new Error('Ending transition must have zero black gap frames.');
  }
}
```
