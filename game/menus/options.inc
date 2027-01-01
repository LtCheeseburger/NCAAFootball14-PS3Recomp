R"opt(
# The PC options: one list for the menus in the game (options.cpp) and for the launcher, which has a test that its own list says the same.
# A line is: variable | name | what it does | choices "value=name; ..." or a range "lowest to highest step n", then the original for a range.
# The first choice is the original PS3 game. "file" names the file in run\ that tools\run_game.bat reads, "page" a page in the game's menu.
file picture.txt
page Display
RSX_SCALE | Resolution | The size of the picture. A larger one is sharper and needs a stronger graphics card. | 1=720p (original); 1080p=1080p; 1440p=1440p; 2160p=4K; 2880p=5K; 4320p=8K
RSX_ASPECT | Shape | For a wide screen. Wider shows more of the field, nothing is stretched. | 16:9=16:9 (original); auto=As the display; 21:9=21:9; 32:9=32:9
RSX_FULLSCREEN | Window | Alt and Enter switch while you play. | 0=Window; 1=Full screen
RSX_FPS | Frame rate | A limit, or none. The speed of the game itself stays the same. | 0=Original (60); 120=120; 144=144; 165=165; 240=240; display=As the display; max=Uncapped
RSX_UPSCALE | Upscaling | For a window larger than the resolution. | cubic=Standard; fsr=FSR 1 (sharper)
RSX_HDR | HDR | HDR must be on in Windows. | off=Off (original); on=On
RSX_HDR_WHITE | HDR white | How bright the white of the score bar is, in nits. | 80 to 500 step 10 | 200
page Graphics
RSX_AA | Edge smoothing | Smooth edges. SMAA keeps more detail. | off=Off (original); fxaa=FXAA; smaa=SMAA
RSX_SHARPEN | Sharpening | 0 is off. | 0 to 100 step 5 | 0
RSX_ANISO | Distant turf | Sharper turf far down the field. | 1=Original; 16=16x
RSX_GRASS | Grass | The 3D blades show in close-ups. | off=Off (original); turf=Better turf; on=Turf and 3D blades
RSX_SHADOWS | Shadows | Sharper shadow outlines. | 1=Original; 2=2x; 4=4x
RSX_AO | Contact shadows | Shade at feet and arms. 0 is off. | 0 to 100 step 5 | 0
RSX_VOLUMETRIC | Light beams | From the lamps and the sun. 0 is off. | 0 to 100 step 5 | 0
page Picture
RSX_BRIGHTNESS | Brightness | 100 is the original. | 50 to 150 step 5 | 100
RSX_CONTRAST | Contrast | 100 is the original. | 50 to 150 step 5 | 100
RSX_SATURATION | Color | 100 is the original. | 50 to 150 step 5 | 100
RSX_BLOOM | Glow | The haze around stadium lights. 100 is the original. | 0 to 100 step 5 | 100
RSX_GLARE | Light flares | The stars on the lamps. 100 is the original. | 0 to 100 step 5 | 100
RSX_DOF | Background blur | In cutscenes and close-ups. 100 is the original. | 0 to 100 step 5 | 100
file performance.txt
page Performance
NCAA_PLAY_FPS | Plays | A steady 30 is smoother than an uneven 40 to 55. Automatic goes to 30 only when this PC keeps missing 60. | 60=60 (original); auto=Automatic; 30=Steady 30
NCAA_PRIORITY | Priority | For a PC with other programs open. | normal=Normal; high=Ahead of other programs
)opt"
