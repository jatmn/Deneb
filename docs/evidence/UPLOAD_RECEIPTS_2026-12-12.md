# Step 7 browser upload retries

**SOURCE + HOST** on 2026-12-12 and 2026-12-13. Tests used temporary directories, the
local HTTPS proxy, the stub backend and simulated browser controls.

The [browser](../../web/www/js/network.js) requests a random 128-bit
reservation from the paired HTTPS administration endpoint. It saves the
key under a SHA-256 digest of the selected bytes in local browser storage
before sending the multipart request with `Idempotency-Key`. A filename
change or page reload leaves the same pending reservation. No transfer
starts when hashing or storage fails. Hashing and reservation have a
combined 30-second deadline. Cancelling or timing out prevents a late
reservation from starting the upload. Before the browser opens the upload
POST, an interruption reports that the file was never sent. After it opens
the POST, an interruption directs the user to check Jobs. Only a confirmed
acceptance retires the browser key. No automatic retry occurs.

The [receipt file](../../web/src/upload_receipt.c) holds the latest 64
reservations on the leased data volume. Its entries contain the random
key, issue order and outcome code. The preparation worker locks the file
and syncs the claim before the API can publish or register a print. A
worker records the admission result before the reply.

- A disconnect before submission, a preparation failure or a queue
  conflict releases the claim. The same key can be tried again.
- A confirmed acceptance replays the saved status without registering
  another job, even after the queue clears.
- An uncertain service reply or a failed receipt write reports an unknown
  outcome. A retry can only replay acceptance or return a conflict.
  An unknown, expired or unfinished claim cannot start a job.
- If the print service reply is lost, the queue record and spool file
  stay available. Immediate dispatch holds the queue lock and uses the
  same start claim as Continue, so another client cannot repeat the start.
  Jobs awaiting configuration changes leave that claim available.

- The [browser fixture](../../web/tests/test_network.cjs) checks repeated
  clicks, cancellation, late reservation replies, low space and key reuse.
- The [HTTPS test](../../web/tests/test_image_https.cjs) retries after a
  disconnect, metadata failure, busy queue lock and conflicting job.
  It checks the retained bytes and counts backend commands across Continue
  and resubmission after a lost service reply or a failed receipt write.
- The [queue test](../../printsvc/tests/test_printsvc.c) checks that a
  failed registration cannot roll back another job's UUID. It checks the
  lock and start claim for immediate and deferred dispatch.
- The [journal test](../../web/tests/test_upload_receipt.c) covers competing
  claims, a released claim, interrupted claims, eviction and a symlink.

**BLOCKED** for live proof on the installed image. Verify interrupted
requests, browser storage, card persistence and free space there. The
guarantee requires the original key and intact card state. Clearing site
data, changing browser or origin, or altering the bytes may request a new
print. Legacy clients and Cura uploads do not use this browser protocol.
