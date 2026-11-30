# Archived: the map page

The day/night US map with the weather panel was removed from the DeskS3 screen in favour of the
Control center page. Nothing here is built.

- `map_page.h` – the map drawing code (sun position, day/night blend, location dot, time box,
  weather panel), the time-drag / glide-back logic and `animateMap()`, as they were in v67.
- `tools/make_map.py` (still in the repo, no longer run) – turns the NASA day and night pictures into `mapdata.h` (the GitHub build used to
  run it with the "Blue Marble" and "Black Marble" images).

The complete firmware as it was with the map lives in git history: commit `8b81f7c`
(`firmware/DeskS3/ui.h` and `firmware/DeskS3/DeskS3.ino`).

To bring it back: put the code back into `ui.h` / `DeskS3.ino`, re-add the `make_map.py` step to
`.github/workflows/build.yml`, give it a page number in `renderPage()`, and restore the `T_MAP`
touch handling (drag = move the time, tap = weather panel).
