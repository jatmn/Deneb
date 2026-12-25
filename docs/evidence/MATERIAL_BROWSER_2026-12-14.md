# Material browser by brand, type and color, 2026-12-14

Roadmap Phase 6, Part A, item 2 names the stock brand, type and color
browser as a parity gap. The stock behaviour is taken only from this
repository's [coverage comparison](../STOCK_UI_COVERAGE.md): stock browses
materials by brand, type and color. No stock profile, screen or asset was
used.

The number of built-in and card profiles below is the one of that day.
[A later record](BUILT_IN_MATERIALS_2026-12-24.md) describes the present list.

## SOURCE

**Material → Set Material** (`ui/src/screens/screen_set_material.c`) already
browsed by brand, then type, then color, using `ui/src/material_browser.h`:

- The ten built-in Generic profiles are always listed, even when the card is
  missing or memory runs low.
- Imported profiles come from the card catalog that
  `common/print/material_catalog.c` writes and reads. The browser reads at
  most 512 directory entries and keeps at most 256 card profiles. When it
  stops early, the brand heading says the list is incomplete.
- Each level shows at most 16 rows per page, with page arrows. The screen
  scrolls vertically like the other screens.
- A choice is saved with `browser_save`, the existing Set Material path. It
  checks that the card profile is unchanged, then sets
  `deneb.system.material_guid` through the UCI settings store. It sends no
  G-code: no heating and no motion.

This change only alters the sort. It was a byte comparison (`strcmp`), so a
name starting with a lowercase letter came after every capitalized name:
`acme` after `Zeta`, and `TPU 95A` before `Tough PLA` among the built-ins.
The browser now compares each name without regard to case, and the exact
spelling breaks a tie. Different spellings (`Acme`, `acme`) stay separate
rows next to each other. Identical names stay together and are ordered by
GUID, which keeps the existing `1. Blue`, `2. Blue` numbering. A result of
zero still means the two records are identical, so the stale-profile check
before a save is unchanged.

A profile without a brand, material or color name is stored by identity
only, as the catalog already did. The browser does not list it, and it
never produces a blank row. The site already said that only profiles with
all three names appear.

The comparison adds no memory or allocation. The test binary's full-catalog
check still requests 50,008 bytes for 266 records, and the static browser
state is 1,920 bytes.

## HOST

Debian host, `cmake -S ui -B build/ci-ui -DBACKEND_COMM_STUB=ON
-DCMAKE_BUILD_TYPE=Debug`. No printer was contacted.

`deneb-material-browser-tests` gained three fixtures:

- Grouping and order: nine profiles across `Acme`, `acme`, `Beta` and
  `zeta`, with mixed-case types and colors. The brands list as `Acme`,
  `acme`, `Beta`, `Generic`, `zeta`; the Generic types as ABS, CPE, CPE+,
  Nylon, PC, PETG, PLA, PP, Tough PLA, TPU 95A. Two identical `Blue` rows
  keep GUID order. The second one, and then a built-in, are saved through
  `browser_save`; the UCI fixture records exactly one set and one commit of
  each GUID. With the old `strcmp` order the fixture fails at the second
  brand row (`Beta` where `acme` is expected).
- Incomplete names: four USB-style profiles with a missing color, an empty
  brand, a blank color and an empty material are each stored as
  `{"guid":…,"version":1}`, both by the host store and by the installed
  USB import (`deneb_material_catalog_parse_record_fd`, then
  `deneb_material_catalog_store_record`). None is listed, every row has
  text, and the `Acme` brand stays one row. A newer identity-only version of a GUID hides
  its older named version.
- Many profiles: 40 brands list on three pages of 16, 16 and 9 rows, in
  order, with types and colors paged under them. With 264 card profiles the
  browser keeps 256, marks the list incomplete and requests no more memory
  than the full catalog.

`deneb-preview-tests` already drives the LVGL Set Material screen through
two brand pages, a type, two color pages and a save; it passes unchanged.

## Not shown

No TARGET result. The browser has not run on the installed image with a
real card and panel, which Phase 6 requires.
