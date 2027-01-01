# Snow and weather: research

Researched 2026-12-27. Nothing was implemented, no game file was changed, and the game was not run. **Snow has not yet been
looked at in the port** ([roadmap](../history/roadmap-2026-12-27.md) N9), so everything here about what is on screen is read from files.

## Short answer

The game already has a snow system. A large part of "10x better" is tuning data it reads from its own files. Real piles and
real dents in the snow are new rendering work.

## What the game already has

Sources: strings in the v1.02 executable, and files read from the disc's `qkl_boot.ast`.

| Piece | Evidence | What it does |
|---|---|---|
| Falling snow | `PclEffectSnow`, `lynx_snow.fx` | Snow particles |
| Snow on the lens | `PclEffectSnowLens`, `lynx_lensPrecipiation.fx` | Flakes and droplets on the camera |
| Footprints | `FootPrintSnow`, `lynx_foot_snow.fx` (`vFootprintTint`) | Flat decals where feet land |
| Foot splashes | `FootSplashSnow`, texture `SplashSnow` | Puff at each step |
| Snow on the field | `newFieldShader.fx` (`Snow`, `Turf_Snow`), textures `grassSnowTileL01`, `turfSnowTileL01` | Snow cover, separate for grass and turf |
| Snow on apron and track | `field_apron.fx`, `stadiumTrack.fx` (`snowLineAmount`, `snowPower`) | Cover beside the field |
| Snow on the stadium | `snowColor` in seats, concrete, stairs, glass and background shaders; `useExteriorSnow`, `stadiumExteriorSnowAmount` | Tint or cover on surfaces |
| Snow lighting | `OvercastSnow`, one `<TEAM>_overcastSnow` file per team, snow color tables | Sky, fog, floodlights, color grade |
| Wind | `windVector` (flags), `windDir_SKY`, `windSpeed_SKY` | Flags and clouds |
| Breath | `PclEffectBreath` | Cold air |
| Precipitation levels | `PRECIPITATION_NONE/LIGHT/MEDIUM/HIGH` | Three strengths |
| Climate | `CITY_WEATHERSNOWPCT`, `CITY_WINTERPRECIPPCT` and related fields | Weather odds per city |

### Settings that are plain text

XML inside `qkl_boot.ast` (compressed entries):

- **Field, per precipitation level** (`GrassOvercastSnow{Light,Medium,Heavy}`, `TurfOvercastSnow...`): `SnowPower`,
  `SnowDegPower`, `FieldColor`, `FootprintCoreTint`, the snow texture, fog density. They have keyframes at 0, 0.5 and 1, so
  the field changes over time. That time is probably game progress; **not confirmed**.
- **Snow lines** (`defaultSnowLinesKeyframes`): `SnowLineAmount` = 0, 0.35, 0.45, 0, 0.6, 0.35, 0.75 at quarter marks. It
  looks like cover building and being cleared (back to 0 at the half). **Meaning not confirmed.**
- **Sky and lights** (`OvercastSnow`): `snowColor` = `0.8 0.8 1 0.05`, fog start, end and color, floodlight halo and beam
  values. The last number of `snowColor` may be the amount of cover on the stadium; **not confirmed**. It is a cheap first test.

The falling-snow particle values (count, size, speed) were **not found** as data. The one particle XML found holds only
sparks. They are probably set in code.

## What is missing

| Wanted | State |
|---|---|
| Deformation (trails, tackle marks) | Only flat footprint decals |
| Blizzard | No level above High. `BLIZZARD` and `Heavy Snow` in the executable are words parsed from the live weather feed |
| Snow on players | The player shaders' wear brushes are dirt and grass only |
| Sideline piles | Partly built, see below |

### Snow piles left over from Madden

Four stadium archives in `qkl_fe2ig.AST.og` hold a mesh named `stadium_snowpile` with the texture `SNOWPILE_COL`. Their names
are NFL ones: Chiefs, Eagles, Packers, and a fourth with `SnowPile_bears`. A `SNOWPILE_COL` also sits in one set in
`qkl_stream.ast`.

The meshes ask for `stadium_snowpile.fx`. That shader was **not found** in `qkl_boot.ast`, `qkl_patch.ast` or `qkl_misc.AST`,
and the executable never names it. So they are probably never drawn. This needs one look in a snow game at one of these
stadiums. The current `qkl_fe2ig.ast` (with the high-school mod) was not scanned.

## What real snow games look like

- **Lines get cleared.** In the NFL, crews may clear sidelines, goal lines, end lines and 10-yard stripes during a game, the
  stripes only away from the offense. They may not clear a spot for a kick; players may, by foot or hand
  ([NBC Sports](https://www.nbcsports.com/nfl/profootballtalk/rumor-mill/news/a-quick-look-at-the-nfls-snow-removal-rules),
  [CBS Sports](https://www.cbssports.com/nfl/news/nfl-adds-new-rule-making-it-a-15-yard-penalty-to-clear-snow-off-field-before-kicks)).
  College rules were not checked.
- The points below are general knowledge, not researched sources:
  - The middle of the field gets trampled to dirty green-white. The edges and end zones stay smooth.
  - Cleared snow ends up in long, uneven ridges behind the benches and past the end lines.
  - Snow sticks to shoulders, helmets, knees and backs after tackles, and builds up over a drive.
  - A blizzard hides the far end of the field, flakes move almost sideways in gusts, and lights get wide halos.

Madden 26 and 27 have weather that changes during a game, including snow that builds up
([RealSport101](https://realsport101.com/article/madden-nfl-27-dynamic-weather-everything-you-need-to-know)). No source found
says how they draw it.

The usual way games dent snow: draw the feet and bodies from above into a height map that keeps its contents, then shade the
snow from that map. Batman: Arkham Origins did this
([GDC 2014 slides](https://www.slideshare.net/colinbb/gdc2014-deformable-snow-rendering-in-batman-arkham-origins)); Rise of the
Tomb Raider used a deferred form of it
([SIGGRAPH 2015 talk](https://history.siggraph.org/learning/labs-rd-rendering-techniques-in-rise-of-the-tomb-raider)).

## Ways to do it here

| Step | Work | Size | Main risk |
|---|---|---|---|
| 0 | Capture Light, Medium and Heavy snow, day and night, grass and turf, in the port and RPCS3. Fix what differs | S-M | The port may draw parts wrong today |
| 1 | **Data tuning:** heavier field cover, thicker fog, more stadium snow, stronger footprints, a slower clearing curve | S-M | The unconfirmed meanings above |
| 2 | **Blizzard:** more and faster particles with gusts, short fog distance, lens snow | M | Particle values must be found in code. Particle cost falls on the CPU, already the limit |
| 3 | **Trails:** keep a top-down map in the renderer, stamp it at each footprint, and replace the snow field shader to read it (darker, with fake depth) | M-L | Needs the footprint draws identified and the field's coordinates |
| 4 | **Body marks:** stamp the same map on tackles and dives | L | Needs player contact positions from the game's memory, not mapped yet |
| 5 | **Sideline piles:** first try to bring back the Madden meshes (supply the missing shader); otherwise the renderer draws its own ridges with depth testing | M-L | Stadiums differ; own geometry needs placement and lighting to match |
| 6 | **Snow on uniforms:** replace the player shaders, add a snow layer on upward surfaces that grows with time and tackles | L | Many shaders (jersey, pants, helmet, skin, cloth) |
| - | Real raised 3D snow on the field | XL | The field is flat geometry. Fake depth is enough at broadcast camera distance |

Recommended order: **0, 1, 2, 3**, then 5 and 6. Steps 0 to 2 give the biggest visible change for the least work.

All of it should be an option that is off by default, as the [modern graphics roadmap](../history/modern-graphics-roadmap.md) requires.
Data changes should be laid over the files when the game loads them, or made in a copy, never in the RPCS3 install. None of
this changes how the ball or players move. Snow affecting gameplay would be a separate job.

## When it should snow

The game decides by the stadium's **city**, not by which teams play, through the city weather fields. So the rule wanted here
mostly exists:

- Random and live weather: leave snow to the city's odds.
- Blizzard: only outdoors, only when the game's own weather is snow at High, and only where the city's snow odds pass a limit.
- Manual weather: allow it if the player picks it, or apply the same city limit. This is a choice still to make.

Not checked: the actual odds per city, whether temperature turns rain into snow, and whether manual weather allows snow in
warm cities. The live weather mode depends on a feed that is probably gone.
