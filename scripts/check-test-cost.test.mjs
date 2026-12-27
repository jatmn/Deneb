// SPDX-License-Identifier: MPL-2.0
import assert from 'node:assert/strict';
import { execFileSync, spawnSync } from 'node:child_process';
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { test } from 'node:test';
import { fileURLToPath } from 'node:url';
import { policy } from './check-test-cost.mjs';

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

test('a new guard reclassifies unchanged code and local fixtures count', () => {
  const cwd = mkdtempSync(join(tmpdir(), 'deneb-cost-'));
  const git = (...args) => execFileSync('git', args, { cwd });
  const write = (name, data) => writeFileSync(join(cwd, name), data);
  try {
    git('init', '-q');
    write('part.c', 'run();\n'.repeat(10));
    git('add', '.');
    git('-c', 'user.name=CI', '-c', 'user.email=ci@example.org', 'commit', '-qm', 'base');
    write('part.c', '#ifdef BACKEND_COMM_STUB\n' + 'run();\n'.repeat(10) + '#endif\n');
    write('check-test-cost.mjs', 'run();\n');
    mkdirSync(join(cwd, 'fixtures'));
    write('fixtures/packet.tsv', '\n  \nreplay\n');
    const script = fileURLToPath(new URL('./check-test-cost.mjs', import.meta.url));
    const result = spawnSync(process.execPath, [script, '--base', 'HEAD'], { cwd, encoding: 'utf8' });
    assert.equal(result.status, 1, result.stderr);
    assert.match(result.stdout, /net 13\), production net -9/);
  } finally {
    rmSync(cwd, { recursive: true, force: true });
  }
});
