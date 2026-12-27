// SPDX-License-Identifier: MPL-2.0
import assert from 'node:assert/strict';
import { execFileSync, spawnSync } from 'node:child_process';
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';
import { policy } from './check-test-cost.mjs';
import { matches, publish, requestNumber } from './report-test-cost.mjs';

test('existing debt limits only net test growth, even with an explanation', () => {
  const base = { tests: 40, production: 100 };
  const cost = (tests, production) => policy(base, { tests, production }, 'Test cost: rollback');
  assert.equal(cost(40, 80).remove, 0);
  assert.equal(cost(43, 110).remove, 0);
  assert.equal(cost(43, 109).remove, 1);
  assert.equal(cost(41, 100).remove, 1);
});

test('growth within project room can still need a one-line reason', () => {
  const base = { tests: 0, production: 100 };
  const after = { tests: 30, production: 100 };
  assert.equal(policy(base, after).remove, 0);
  assert.equal(policy(base, after, 'Test cost: \nnext line').missing, true);
  assert.equal(policy(base, after, 'Details\nTest cost: recovery').missing, false);
  assert.equal(policy(base, { ...after, tests: 29 }).missing, false);
  assert.equal(policy(base, { ...after, tests: 31 }).remove, 1);
});

test('count inline C guards, shell self-test helpers and local fixtures', () => {
  const cwd = mkdtempSync(join(tmpdir(), 'deneb-cost-'));
  const git = (...args) => execFileSync('git', args, { cwd });
  const write = (name, data) => writeFileSync(join(cwd, name), data);
  try {
    git('init', '-q');
    write('part.c', 'run();\n'.repeat(10));
    const pins = '# --- Offline self-test ---\nexpect_failure() {\n    check\n}\nrun_selftest() (\n    expect_failure\n)\n';
    write('pins.sh', pins);
    git('add', '.');
    git('-c', 'user.name=CI', '-c', 'user.email=ci@example.org', 'commit', '-qm', 'base');
    write('part.c', '#ifdef BACKEND_COMM_STUB\n' + 'run();\n'.repeat(10) + '#endif\n');
    write('pins.sh', pins.replace('    check', '    setup\n    check') + 'run_live\n');
    write('check-test-cost.mjs', 'run();\n');
    mkdirSync(join(cwd, 'fixtures'));
    write('fixtures/packet.tsv', '\n  \nreplay\n');
    const script = fileURLToPath(new URL('./check-test-cost.mjs', import.meta.url));
    const result = spawnSync(process.execPath, [script, '--base', 'HEAD'], { cwd, encoding: 'utf8' });
    assert.equal(result.status, 1, result.stderr);
    assert.match(result.stdout, /net 14\), production net -8/);
  } finally {
    rmSync(cwd, { recursive: true, force: true });
  }
});

test('a rebuilt merge supersedes stale PR base metadata and clears only its own review', () => {
  const user = { login: 'github-actions[bot]', id: 41898282 };
  const pr = { number: 7, user: { login: 'dev' }, base: { ref: 'main', sha: 'old-base' }, head: { sha: 'new' },
    mergeable: true, merge_commit_sha: 'merge', state: 'open' };
  const refs = { merge: 'merge', base: 'base', head: 'new' };
  const comments = [], reviews = [], writes = [];
  function api(path, method, fields) {
    if (path === 'git/ref/heads/main') return { object: { sha: 'base' } };
    if (!method) return path.startsWith('issues/') ? comments : reviews;
    writes.push([method, path]);
    if (method === 'POST' && fields.event === 'REQUEST_CHANGES') {
      const review = { user, ...fields, id: 8, state: 'CHANGES_REQUESTED' };
      reviews.push(review, { ...review, id: 9, user: pr.user }, { ...review, id: 10, body: 'other check' });
      return review;
    }
    if (method === 'POST') comments.push({ user, id: 6, ...fields });
    if (method === 'PATCH') Object.assign(comments[0], fields);
  }
  assert.ok(matches(api, pr, refs));
  assert.ok(!matches(api, pr, { ...refs, merge: 'old-merge' }));
  assert.ok(!matches(api, pr, { ...refs, base: 'old-base' }));
  assert.ok(!matches(api, pr, { ...refs, head: 'old' }));
  const before = { tests: 0, production: 100 }, after = { tests: 30, production: 100 };
  const run = () => publish(api, pr, { refs, before, after, ...policy(before, after, pr.body),
    added: { tests: 30, production: 0 }, removed: { tests: 0, production: 0 }, churn: 30, warn: true });
  run();
  run();
  const [{ body }] = comments;
  assert.match(body, /state=CHANGES_REQUESTED head=new base=base /);
  assert.match(body, /🚫 CHANGES REQUESTED/);
  assert.match(body, /Base .*\/commit\/base\).*Head .*\/commit\/new\)/);
  const event = { action: 'edited', issue: { ...pr, pull_request: {} }, changes: { body: { from: body } },
    comment: { user, body: body.replace('[ ]', '[x]') } };
  assert.equal(requestNumber(event), 7);
  event.comment.body += ' extra edit';
  assert.equal(requestNumber(event), undefined);
  pr.body = 'Test cost: recovery needs a new process';
  run();
  assert.match(comments[0].body, /state=ADVISORY .*\n### 📝 Explanation provided/);
  assert.deepEqual(writes, [['POST', 'issues/7/comments'], ['POST', 'pulls/7/reviews'],
    ['PATCH', 'issues/comments/6'], ['PUT', 'pulls/7/reviews/8/dismissals']]);
});
