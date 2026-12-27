// SPDX-License-Identifier: MPL-2.0
// Run from the repository root. Only Git and the host JS runtime are needed.
import { execFileSync } from 'node:child_process';
import { appendFileSync, readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';

const limit = 30;
const allowance = production => Math.floor(limit * Math.max(0, production) / 100);
const git = (...args) => execFileSync('git', args, { encoding: 'utf8', maxBuffer: 128 * 1024 * 1024 });

function fileKind(path, firstLine) {
  if (/(^|\/)(vendor|node_modules)\//.test(path) ||
      /^(common\/lodepng\/|common\/print\/builtin_materials\.h$|ui\/(lib\/lvgl|src\/(assets|fonts))\/|motion-controller\/stock\/|\.github\/workflows\/)/.test(path) ||
      /\.lock$/.test(path)) return;
  if (/(^|\/)fixtures?\//.test(path)) return 'test';
  if (/\.md$/i.test(path)) return;
  if (/(^|\/)(tests?|test[-_]support|__tests__)\//.test(path) ||
      /(^|\/)(selftests?|tests?|fixtures?|spec)[_.-]/.test(path) ||
      /[_.-](selftests?|tests?|fixtures?|spec|stub)(\.[^./]+)?$/.test(path) ||
      /^motion-controller\/(reference|modern)\/(probe\.c|check\.sh)$/.test(path) ||
      /^tools\/deneb-(active-physical-soak-runner|printsvc-(smoke(-compare|-verify)?|stability|valgrind|stock-baseline))\.sh$/.test(path)) return 'test';
  if (/\.(c|h|[cm]?js|ts|html|css|py|awk|gcode|dtsi?)$/.test(path)) return 'source';
  if (/\.(sh|init)$/.test(path) || /^#!.*\b(ba|da|a)?sh\b/.test(firstLine)) return 'shell';
}

// Recognize Deneb's top-level shell selftests and positive host-only C guards.
// Nested conditionals must not end the enclosing test branch.
function inlineTests(path, kind) {
  if (kind === 'shell') {
    let end;
    return line => {
      if (/^(run_)?selftest\(\)\s*[{(]\s*$/.test(line)) end = line.includes('{') ? '}' : ')';
      if (!end) return false;
      if (line.trimEnd() === end) end = undefined;
      return true;
    };
  }
  if (!/\.[ch]$/.test(path)) return () => false;
  const guards = [];
  return line => {
    const directive = /^\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)/.exec(line);
    if (directive) {
      const [, op, condition] = directive;
      if (op === 'endif') return guards.pop();
      if (op === 'else' || op === 'elif') guards.pop();
      const test = op !== 'ifndef' && !condition.includes('||') &&
        /^\s*(?:defined\s*\(\s*)?(?:BACKEND_(COMM|ZMQ)_STUB|DENEB_PRINTSVC_HOST_STUB|DENEB_TEST_\w+|DENEB_\w+_(?:FIXTURE|TEST_HOOK))\b/.test(condition);
      guards.push(guards.at(-1) || test);
    }
    return guards.at(-1);
  };
}

function inventory(revision) {
  const result = { tests: 0, production: 0, lines: new Map() };
  let records;
  try {
    // -z separates the path and line number even for names containing newlines.
    records = git('grep', '-GIzn', '--no-color', '--no-column', '--no-heading', '--no-break',
      '-e', '[^[:space:]]', ...(revision ? [revision] : ['--untracked']), '--');
  } catch (error) {
    if (error.status === 1) return result; // No nonblank text in this tree.
    throw error;
  }
  let path, kind, inline;
  for (const [, name, number, line] of records.matchAll(/([^\0]+)\0(\d+)\0([^\n]*)\n/g)) {
    const file = revision ? name.slice(revision.length + 1) : name;
    if (file !== path) {
      path = file;
      kind = fileKind(path, line);
      inline = inlineTests(path, kind);
    }
    if (!kind) continue;
    if (kind === 'test' || inline(line)) {
      result.tests++;
      if (!result.lines.has(path)) result.lines.set(path, new Set());
      result.lines.get(path).add(Number(number));
    } else {
      result.production++;
    }
  }
  return result;
}

// Only the advisory needs diff hunks. The limit uses whole inventories, so
// adding a guard or moving a file can reclassify lines even without edits.
function churn(before, after, base, head) {
  const revisions = head ? [base, head] : [base];
  const changed = new Set(git('diff', '--no-renames', '--name-only', '-z', ...revisions, '--').split('\0'));
  let added = 0, removed = 0;
  for (const file of new Set([...before.lines.keys(), ...after.lines.keys()])) {
    const old = before.lines.get(file), current = after.lines.get(file);
    if (!changed.has(file)) {
      if (!old) added += current.size; // Untracked files have no Git hunks.
      continue;
    }
    const patch = git('--literal-pathspecs', 'diff', '--no-renames', '--no-color', '--no-textconv',
      '--no-ext-diff', '-U0', ...revisions, '--', file);
    for (const [, a, n = 1, b, m = 1] of patch.matchAll(/^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@/gm)) {
      for (let i = 0; i < n; i++) if (old?.has(+a + i)) removed++;
      for (let i = 0; i < m; i++) if (current?.has(+b + i)) added++;
    }
  }
  return { added, removed };
}

export function policy(before, after, body) {
  const growth = after.tests - before.tests;
  const product = after.production - before.production;
  const budget = allowance(product);
  const excess = growth - budget;
  // Reducing tests until either the project or the change fits is sufficient.
  const remove = Math.max(0, Math.min(after.tests - allowance(after.production), excess));
  const reason = growth >= 30 && excess > 0;
  const missing = reason && !/^Test cost:[ \t]+\S/im.test(body ?? '');
  return { growth, product, budget, remove, reason, missing };
}

function describe({ tests, production }) {
  const ratio = production ? (100 * tests / production).toFixed(2) + '%' : 'n/a';
  const room = allowance(production) - tests;
  const balance = room < 0 ? `${-room} lines over` : `${room} lines left under`;
  return `${tests} test and fixture lines / ${production} production lines (${ratio}). ${balance} the ${limit}% limit.`;
}

function comparison(args) {
  const [mode, ref] = args;
  if (!args.length) return { base: git('merge-base', 'origin/main', 'HEAD').trim() };
  if (mode === '--inventory' && args.length === 1) return {};
  if (mode === '--base' && ref && args.length === 2) {
    return { base: git('rev-parse', '--verify', '--end-of-options', ref + '^{commit}').trim() };
  }
  if (mode === '--ci' && args.length === 1) {
    const event = JSON.parse(readFileSync(process.env.GITHUB_EVENT_PATH, 'utf8'));
    if (process.env.GITHUB_EVENT_NAME === 'pull_request') {
      if (!event.pull_request) throw Error('Missing pull request');
      return { base: 'HEAD^1', head: 'HEAD', pr: event.pull_request };
    }
    if (process.env.GITHUB_EVENT_NAME === 'merge_group') {
      if (!event.merge_group?.base_sha) throw Error('Missing merge group base');
      return { base: event.merge_group.base_sha, head: 'HEAD' };
    }
    return { head: 'HEAD' };
  }
  throw Error('Usage: bun scripts/check-test-cost.mjs [--inventory | --base REF | --ci]');
}

function main(args) {
  const { base, head, pr } = comparison(args);
  const after = inventory(head);
  const report = ['Project: ' + describe(after)];
  const warn = head ? '::warning::' : 'Warning: ';
  const error = head ? '::error::' : 'Error: ';
  if (base) {
    const before = inventory(base);
    const { added, removed } = churn(before, after, base, head);
    const { growth, product, budget, remove, reason, missing } = policy(before, after, pr?.body);
    report.unshift('Base: ' + describe(before));
    report.push(`Tests +${added}/-${removed} (net ${growth}), production net ${product}. ` +
      `Production growth allows ${budget} new test lines.`);
    if (added + removed >= 100 || reason) {
      report.push(warn + 'Review test cost. Check for duplicate cases and reusable fixtures.');
    }
    if (remove) {
      report.push(error + `Remove at least ${remove} low-value test line${remove === 1 ? '' : 's'}. ` +
        'A "Test cost:" line cannot waive the limit.');
      process.exitCode = 1;
    } else if (missing && (pr || !head)) {
      report.push((pr ? error : '') + 'Include a "Test cost:" line in the PR description explaining the risk and why cheaper coverage falls short.');
      if (pr) process.exitCode = 1;
    }
  }
  console.log(report.join('\n'));
  if (head && process.env.GITHUB_STEP_SUMMARY) {
    const summary = report.join('\n\n').replaceAll(/::(error|warning)::/g, '**$1** ');
    appendFileSync(process.env.GITHUB_STEP_SUMMARY, '### Test cost\n\n' + summary + '\n');
  }
}

if (fileURLToPath(import.meta.url) === process.argv[1]) main(process.argv.slice(2));
