# Material identity across clients

2026-12-12 · Step 7 · **SOURCE + HOST**

The touchscreen, Web API and Digital Factory fallback share the image’s
`deneb.system.material_guid` and `deneb.system.nozzle_size` settings.
Legacy builds retain `ultimaker.option`. The image never imports those
values. The [install policy](../PLATFORM_MODERNIZATION_ROADMAP.md) requires
a full wipe from either old Deneb or stock firmware.

The Cura catalog keeps each built-in GUID and version once. An import
cannot replace a built-in row. Among imported records for the same
case-insensitive GUID, the highest version wins. A tie uses the first
GUID spelling in byte order. Loaded labels and the touchscreen browser
use the same rule. Label bytes outside printable ASCII are rejected.

The [Digital Factory response test](../../dfsvc/tests/test_response.c)
passed with conflicting settings in a fake UCI command, both with and
without `DENEB_IMAGE_STORAGE`. The [browser test](../../ui/tests/test_material_browser.c)
passed with signed and unsigned `char`, including case variants, version
ties, a built-in collision and an invalid byte. Host CTests for cluster
configuration, print service and screen presentation also passed.

**BLOCKED** for live confirmation. Check the selected profile after a
restart and compare the touchscreen, Cura and paired cloud status on an
installed image. These tests used no printer or cloud connection.
