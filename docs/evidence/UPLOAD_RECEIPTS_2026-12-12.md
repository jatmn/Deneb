# Step 7 browser upload retries

**SOURCE + HOST** on 2026-12-12. Tests used temporary directories, the
local HTTPS proxy, the stub backend and simulated browser controls.

The [browser](../../web/www/js/network.js) requests a random 128-bit
reservation from the paired HTTPS administration endpoint. It saves the
key under a SHA-256 digest of the selected bytes in local browser storage
before sending the multipart request with `Idempotency-Key`. A filename
change or page reload leaves the same pending reservation. No transfer
starts when hashing or storage fails. A confirmed acceptance or a
low-space refusal retires the browser key. Other uncertain outcomes keep
it. No automatic retry occurs.

The [receipt file](../../web/src/upload_receipt.c) holds the latest 64
reservations on the leased data volume. Its entries contain the random
key, issue order and outcome code. The preparation worker locks the file
and syncs the claim before the API can publish or register a print. A
worker saves the final status before the reply. A repeated key returns
the stored status and indicates a replay on success. It never republishes
the file. An unknown, expired or unfinished claim cannot start a job.

- The [browser fixture](../../web/tests/test_network.cjs) checks repeated
  clicks, cancellation, low space, a lost response and reuse of the key.
- The [HTTPS test](../../web/tests/test_image_https.cjs) removes the
  simulated completed job before resubmission. The retry returns the
  earlier acceptance and leaves the queue empty.
- The [journal test](../../web/tests/test_upload_receipt.c) covers competing
  claims, an interrupted claim, eviction, low space and a symlink.

**BLOCKED** for live proof on the installed image. Verify interrupted
requests, browser storage, card persistence and free space there. The
guarantee requires the original key and intact card state. Clearing site
data, changing browser or origin, or altering the bytes may request a new
print. Legacy clients and Cura uploads do not use this browser protocol.
