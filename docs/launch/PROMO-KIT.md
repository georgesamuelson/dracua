# Dracua Launch Promo Kit (`#22` / `DRC-36`)

> **Owner-only publishing:** Agents draft specifications, storyboards, and copy locally only. George
> Samuelson approves every sample cut and publishes every post, video, and release himself.
>
> **Off-repo media rule (`X5-HYGIENE` and `S1-SITE`):** Store all working cuts, renders, promo cards,
> thumbnails, audio stems, and font packages strictly outside git in `~/Movies/Dracua promo/`. Never commit
> `.mp4`, `.mov`, `.wav`, `.png` promo cards, screenshots, or draft font files to this repository.

## 1. Local Off-Repo Production Directory

Keep every binary production asset in one clean local folder on George's Mac outside the repository:

```text
~/Movies/Dracua promo/
├── brand/                 # Approved finished Slim wolf PNGs (r17/r26), Wide B, Tall B, wordmark raster
├── audio/                 # Brand-kit WAV stems only (Trailer hit, Wolf quick growl, Wolf slow growl)
├── fonts-ofl/             # League Gothic and Inter OFL editing fonts only (NEVER any draft font file)
├── cards/                 # 1200x630, 1280x720, 1080x1080, 1080x1920 static promo cards + 168 px checks
├── thumbnails/            # 1280x720 YouTube thumbnails (Variant A and Variant B)
├── lower-thirds/          # 1920x1080 chapter lower thirds
├── samples/               # 8-12 s sample cut + 1 card + 1 thumbnail mock for George sign-off
├── m1-core-driver/        # DRC-37 vertical short (~27 s)
├── m2-agent-ready-site/   # DRC-38 wide (~3 min) + vertical short (~25 s)
├── m3-multi-session/      # DRC-39 vertical short (~27 s; optional wide if 3-OS CI is green)
└── m4-dracua-app/         # DRC-40 wide (3-5 min) + 4 vertical shorts (20-30 s each)
```

## 2. Locked v3 Palette & `THEME` RGB Override

All dracua promo graphics, videos, thumbnails, and lower thirds obey George's locked v3 palette from
`special-attraction/docs/style-guide.md`. **Pure white and retired v1/v2 colors are strictly forbidden.**

| Role | Token | Hex | RGB Tuple | Usage Rule |
|---|---|---|---|---|
| Primary background | Obsidian | `#0A0A0C` | `(10, 10, 12)` | Base canvas; plain `#0A0A0C` when only words remain on screen |
| Elevated surface | Pitch Black | `#171418` | `(23, 20, 24)` | Cards, terminal chrome, and lower-third containers |
| Inset panel | Deep Surface | `#100E12` | `(16, 14, 18)` | Code blocks, JSON wire panels, and recessed frames |
| Primary text | Warm Ivory | `#F4E9D4` | `(244, 233, 212)` | All headlines, captions, and setup text (never pure white) |
| Supporting text | Aged Bone | `#D7C5A4` | `(215, 197, 164)` | Secondary labels, subtitles, and metadata |
| Muted metadata | Pale Ash | `#AAA49D` | `(170, 164, 157)` | Hairline descriptors and quiet annotations |
| Hero accent | Blood Crimson | `#D40828` | `(212, 8, 40)` | The one word that matters, borders, camera ring, and `.com` dot |
| Lit caption word | Lit Crimson | `#E0263F` | `(224, 38, 63)` | Active karaoke word in video captions only |
| Gold accent | Antique Gold | `#B08A46` | `(176, 138, 70)` | Light architectural accents and badge hairlines |
| Gold highlight | Gilt Highlight | `#D2B66F` | `(210, 182, 111)` | Subtle specular ticks and secondary tags |
| Faint hero aura | Crimson Glow | `rgba(212, 8, 40, 0.18)` | `(212, 8, 40)` @ 18% | Behind George or primary hero screen only; never behind bare text |

**Forbidden colors:** `#fff`, `#ffffff`, `rgb(255, 255, 255)`, `color: white`, and retired v1/v2 values
(`#B50C24`, `#990D20`, `#E00724`, and `#F0E7D4`).

**Mandatory `special-attraction/studio` `THEME` override:** Every Python or render script used for dracua
must override `THEME` explicitly to the locked v3 RGB values:

```python
THEME = {
    "bg": (10, 10, 12),          # #0A0A0C Obsidian
    "surface": (23, 20, 24),     # #171418 Pitch Black
    "inset": (16, 14, 18),       # #100E12 Deep Surface
    "ivory": (244, 233, 212),    # #F4E9D4 Warm Ivory
    "bone": (215, 197, 164),     # #D7C5A4 Aged Bone
    "ash": (170, 164, 157),      # #AAA49D Pale Ash
    "crimson": (212, 8, 40),     # #D40828 Blood Crimson
    "lit_red": (224, 38, 63),    # #E0263F Lit Crimson (video captions)
    "gold": (176, 138, 70),      # #B08A46 Antique Gold
    "gilt": (210, 182, 111),     # #D2B66F Gilt Highlight
}
```

## 3. Typography, Spacing, & Font Hygiene

| Surface | Typeface | Case & Weight | Size & Tracking | Strict Rules |
|---|---|---|---|---|
| Big hit words | League Gothic (OFL) | Uppercase, condensed | Full width inside margins (auto-fit) | Two words maximum per slam; stays inside edges even during hit shake |
| Draft hit word artwork | Approved pre-rendered PNG only | Uppercase red (`#D40828`) | Pre-rendered raster artwork | Never copy, commit, bundle, or embed any draft font file |
| Wide captions (`1920x1080`) | Inter Bold (OFL) | Sentence case | `82 px` | 3 to 5 words per line; one word lit in `#E0263F`; near bottom or beside camera |
| Tall captions (`1080x1920`) | Inter Bold (OFL) | Sentence case | `76 px` (down to `70 px`, minimum `57 px`) | Positioned `1,300` to `1,395 px` from top; mutually exclusive with big phrases |
| Small labels & handles | Inter Medium (OFL) | Mixed or uppercase | `17%` tracking (~1/6 letter size; `7 px` at `40 px`) | Never overlaps face, screen proof, or safe-zone HUD overlays |
| Website wordmark | Approved raster picture | Always lowercase `georgesamuelson.com` | `.com` in `#D40828` | Never retype in an unapproved font; never capitalize |

**Mutual exclusion and sound-off rules:**

- Never show a big phrase and a caption at the same time. While a big phrase holds (~1.0 s), captions hide
  completely, then resume afterward.
- Captions never repeat a big word already on screen.
- Every spoken word appears either in captions or as a big word. Complete a full sentence in captions before
  a punchline big phrase lands alone on `#0A0A0C` so the cut reads coherently with the sound off.
- Never show "Recorded with Screenmail" in any dracua promo card, clip, or full video.
- **No flashing anywhere.** Use clean cuts, smooth fades, and brief hit shake only on rare big hits.

## 4. Static Promo Cards, Thumbnails, & Lower Thirds

All static artwork stays dark (`#0A0A0C` with at most `rgba(212, 8, 40, 0.18)` glow), carries at most two
lines and five total words, shows one real dracua proof screen (never a whole cluttered desktop), leaves the
bottom-right quadrant clear for platform duration badges, and **must remain readable when downscaled to
`168 px` wide**.

| Asset | Dimensions | Target Use | Layout & Proof Requirements |
|---|---|---|---|
| Card 1 (Link / OG) | `1200x630` | X card, GitHub social preview, web share | Left: 2-line ivory/crimson headline (max 5 words); right: one zoomed dracua terminal or 3D ladder proof; bottom-right clear |
| Card 2 (Wide) | `1280x720` | YouTube / X wide preview | Dark obsidian backdrop, faint crimson glow, one real dracua screen or cropped visual, verified at `168 px` wide |
| Card 3 (Square) | `1080x1080` | Square social feeds | Centered proof frame, tight 2-line top hook, lowercase `georgesamuelson.com` bottom-left, bottom-right clear |
| Card 4 (Vertical) | `1080x1920` | Shorts / Reels / vertical X cover | Safe zone clears top `8%` (`154 px`), bottom `26%` (`499 px`), and lower-right `15%` (`162 px`) |
| YouTube Thumbnail A | `1280x720` | M2 & M4 wide videos | George close-up (real photo, zero AI face edits) + 2-line hook (ivory League Gothic setup + crimson punch word) + one real dracua crop |
| YouTube Thumbnail B | `1280x720` | Alternate A/B candidate | Cropped finished Slim wolf (`r17` or `r26`, never redrawn/recolored/stretched) + 2-line hook + real dracua crop |
| Chapter Lower Thirds | `1920x1080` | M2 & M4 wide chapters | Transparent overlay, bottom-left `#171418` pill with `2 px` `#D40828` left bar, Inter Medium (`17%` tracking) chapter tag + ivory title |

## 5. Unified Dracua App & Web Mark vs. George's Slim Wolf Brand Files

Dracua ships two distinct visual marks with clear, non-overlapping roles:

1. **Dracua App & Web Mark (product emblem):** An obsidian squircle (`#0A0A0C` to `#171418` with a
   centered `startRadius: 0` crimson aura), a blood-crimson (`#D40828`) crescent cradle, warm-ivory
   (`#F4E9D4`) twin fangs crowned by a crimson bridge and warm-ivory top edge, and a centered nested
   warm-ivory diamond inside the bottom band of the crescent. This single unified product mark ships across:
   - **`Dracua.icns` (`apps/Dracua/Scripts/make-icon.swift`):** Build-time CoreGraphics and `iconutil` app
     icon for `Dracua.app`.
   - **macOS menu-bar template icon (`apps/Dracua/Sources/DracuaAppCore/StatusItemController.swift`):**
     Custom `18x18 pt` monochrome template `NSImage` (`isTemplate = true`) of the crescent, twin fangs, and
     nested cutout diamond with four visually distinct badge states (`.idle`, `.active`, `.approvalPending`,
     and `.panic`) adapting cleanly to Light and Dark Mode menu bars.
   - **Web surfaces (`site/assets/favicon.svg`, `site/index.html`, and `site/assets/dracua-hero.svg`):**
     Exact SVG parity using the locked v3 palette with zero pure white and zero external URLs.
2. **George's Slim Wolf Brand Files (creator mark):** Use only George's finished Slim wolf files (`r17` or
   `r26` with ivory eyes), `Wide B - website.png`, and `Tall B - website.png` for George's brand endings
   and YouTube Thumbnail B. **Never redraw, recolor, or stretch the wolf, and never replace or merge it
   with the Dracua product mark.**

### Full Wide Videos (`1920x1080` — `Wide B - website.png`)

1. **Question card (`0.00 s` to `2.00 s`):** Full-frame Wide question card (`WHAT SHOULD WE MAKE QUIT
   NEXT?`) on `#0A0A0C`.
2. **Sign-off over wolf eyes (`2.00 s` to sign-off end):** Wolf eyes open in the dark with slow blink while
   George delivers: `"Always remember, I got your back. Once I do, I got it from here."` Fade George out
   before his trailing breath.
3. **Wolf slam (`+0.00 s` to `+3.00 s`, zero black gap):** `Wolf - quick growl.wav` hits at `0.55 s` into the
   transition, slamming directly into `Wide B - website.png` (finished wolf with lowercase
   `georgesamuelson.com`) for a ~3.0 s hold.

### Short Vertical Clips (`1080x1920` — `Tall B - website.png`)

1. **Omit question card and spoken sign-off.**
2. **Wolf eyes stare (`0.00 s` to `0.75 s`):** Ivory wolf eyes stare directly in plain `#0A0A0C` with zero
   blink.
3. **Logo slam (`0.75 s` to `2.55 s`, zero black gap):** Hit with `Wolf - quick growl.wav`, slam directly
   into `Tall B - website.png`, and hold `1.80 s`.

## 6. Zero-Music Audio Specification

- **Music:** Strictly zero background music.
- **Voice priority:** George's voice leads every cut; every spoken word remains crisp and unmasked.
- **Approved brand-kit stems (kept off-repo):** `Trailer hit.wav` (primary big hit), `Wolf - quick
  growl.wav` (standard endings and shorts), and `Wolf - slow growl.wav` (reserved for major dramatic
  endings).
- **Hit discipline:** 1 to 2 big hits in a vertical short, 3 at most in a full wide video; soft thud pairs
  carry routine transitions. Play big hits full length and fade them out slowly under voice (no sudden
  drop).
- **Loudness & peaks:** Target `-16 LUFS` integrated loudness with true peaks strictly under `-1.5 dB`.
- **Playback check:** Review every final mix on a phone speaker before delivery.

## 7. Sample-First Gate & Independent 4-Script QA Checklist

Before producing any full milestone video, deliver **one static card, one `8` to `12 s` sample clip, and one
thumbnail mock** for George's sign-off.

Before George reviews any finished cut, an **independent reviewer (not the editor)** runs all four studio
QA checks and logs pass/fail results locally in `~/Movies/Dracua promo/`:

| QA Gate | Script / Tool | Pass Criteria |
|---|---|---|
| 1. Words & captions | `transcript_check.py` | 100% word-for-word parity with audio, Oxford commas everywhere, US English, zero missed words, question marks only on questions, zero big-word/caption overlap, sound-off readability verified |
| 2. Privacy & secrets | `privacy_check.py` | Zero credentials, emails, private paths, or stray desktop windows visible; every sensitive zone covered by `PRIVATE` masks or cropped out; `[redacted]` verified in JSON frames |
| 3. Sound & mix | `quiet_points.py`, `join_check.py`, loudness meter, phone speaker | Zero music, `-16 LUFS` (±1 LU), peaks `< -1.5 dB`, zero clipped audio joins, big hits fade slowly under voice, clean playback on a real phone speaker |
| 4. Edges & safe zones | `word_edges.py` + `168 px` downscale check | Zero clipped letters (including during hit shake), tall captions strictly within `1,300–1,395 px`, top `8%` / bottom `26%` / lower-right `15%` clear, thumbnails and cards legible at `168 px` wide, zero flashing, zero pure white |

## 8. Six Open Decisions Waiting on George

Hold final render locks until George signs off on these six items:

1. **Voiceover vs. captions-only shorts:** Confirm whether George will record voiceover and sign-off for
   M1 through M4, or whether any vertical short should ship captions-only.
2. **Big-word copy lock:** Approve the exact 1-to-2-word big phrases in
   [docs/launch/M1-M4-STORYBOARDS.md](M1-M4-STORYBOARDS.md).
3. **Tall question-card ruling:** Currently undecided; wide full videos use the locked Wide question card,
   while vertical shorts omit it unless George rules otherwise.
4. **On-camera framing:** Confirm real footage in a round red-ringed camera frame (zero AI face edits) vs.
   screen-only cuts with voiceover.
5. **M4 short titles & winning thumbnail:** Confirm the four M4 vertical short titles (`ONE APP HOLDS THE
   KEYS`, `WATCH IT WORK`, `IT ASKS YOU FIRST`, and `STOP EVERYTHING`) and pick Thumbnail A vs. Thumbnail B.
6. **Posting order & finished website font (`DRC-20`):** Confirm milestone publishing sequence and whether
   `site/` ships with George's finished website font before filming M2.
