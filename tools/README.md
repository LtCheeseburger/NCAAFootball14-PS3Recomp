# The tools

Each script explains itself at its top. Run Python scripts with `python -I`.

| Job | Files |
|---|---|
| Set up and build | `check_setup.py`, `lift_all.py` (with `extract_spu_modules.py`, `lift_spu_modules.py`, `lift_spu_elf_segments.py`), `ppu_hotfix.py`, `spu_hotfix.py`, `native_vmx.py`, `ppu_rewrite.py`, `build_game_dll.py`, `build_game.bat` |
| What a player runs | `setup_game.py`, `copy_game.py`, `install_cfbr.py` (College Football Revamped over the copy), `make_hdd0_view.py`, `run_game.bat`, `update.py` (a newer release from GitHub) |
| Make a mod | `make_mod.py`: a `.cfbrmod` from a folder or a `.pkg` |
| Change our entries in the menus | `menu_script.py`: `game/menus/menus.as` to the code of the game's menus; `menu_picture.py`: the picture on the Mods tile ([docs/menus.md](../docs/menus.md)) |
| Release | `make_release.py`, `pipeline_list.py` with its list `pipelines.txt` |
| Test | `run_tests.py` runs every `test_*.py`; `run_toolkit_tests.py` runs the toolkit's own |
| The map of the game's functions | `function_map.py`, `name_functions.py`, `code_facts.py`, `profile_atlas.py` |
| Measure speed | `perf_report.py` (a player's log), `frame_stats.py`, `replay_bench.py`, `slow_frames.py`, `spu_jobs.py`, `scene_times.py`, `sample_native.py`, `exhibition_report.py`, `measure_exhibition.ps1` |
| Look at the running game | `shot_window.ps1`, `peek_guest.py`, `job_trace.py`, `memory_pools.py` (how full the game's memory is: [docs/memory.md](../docs/memory.md)) |
| Graphics | `check_light.py`, `rd_frame_summary.py` and `rd_inspect.py` (inside RenderDoc), `bmp2png.py`, `rpcs3ref/` (compare with RPCS3), `raytest/` (shelved ray tracing test) |
| Mod data | `scorebug_fix.py` |
| One-time analysis of the game program | `inventory.py`, `import_coverage.py`, `spu_modules.py`, `spu_cache_map.py`, `compare_lifts.py` |

**Changing one of these makes every player run setup again:** `lift_all.py`, `extract_spu_modules.py`, `lift_spu_modules.py`,
`lift_spu_elf_segments.py`, `ppu_hotfix.py`, `native_vmx.py`, `spu_hotfix.py`, `ppu_rewrite.py`, `build_game_dll.py`. Even a comment counts.
