// SPDX-License-Identifier: MPL-2.0
// Run from the repository root. Only Git and the host JS runtime are needed.
import { execFileSync } from 'node:child_process';
import { appendFileSync, readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';

export const limit = 30;
export const allowance = production => Math.floor(limit * Math.max(0, production) / 100);
export const explained = body => /^Test cost:[ \t]+\S/im.test(body ?? '');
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
    let helpers = false, end;
    return line => {
      // check-upstream-pins.sh groups test-only functions before the entry point.
      // Their own closing braces and subshells don't end the section.
      if (/^# --- Offline self-test\b/.test(line)) helpers = true;
      if (/^(run_)?selftest\(\)\s*[{(]\s*$/.test(line)) {
        helpers = false;
        end = line.includes('{') ? '}' : ')';
      }
      if (!end) return helpers;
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
    records = git('grep', '-GIzn', '--no-color', '--no-column', '--no-heading', '--no-break', '--no-textconv',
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
    const category = kind === 'test' || inline(line) ? 'tests' : 'production';
    result[category]++;
    if (!result.lines.has(path)) result.lines.set(path, new Map());
    result.lines.get(path).set(Number(number), category);
  }
  return result;
}

// Only the advisory needs diff hunks. The limit uses whole inventories, so
// adding a guard or moving a file can reclassify lines even without edits.
function changes(before, after, base, head) {
  const revisions = head ? [base, head] : [base];
  const changed = new Set(git('diff', '--no-renames', '--name-only', '-z', ...revisions, '--').split('\0'));
  const added = { tests: 0, production: 0 }, removed = { tests: 0, production: 0 };
  function count(totals, lines, start, size) {
    for (let i = 0; i < size; i++) {
      const category = lines.get(Number(start) + i);
      if (category) totals[category]++;
    }
  }
  for (const file of new Set([...before.lines.keys(), ...after.lines.keys()])) {
    const old = before.lines.get(file), current = after.lines.get(file);
    // Include untracked files, which have no Git hunks.
    if (!old || !current) {
      const totals = old ? removed : added;
      for (const category of (old ?? current).values()) totals[category]++;
      continue;
    }
    if (!changed.has(file)) continue;
    const patch = git('--literal-pathspecs', 'diff', '--no-renames', '--no-color', '--no-textconv',
      '--no-ext-diff', '-U0', ...revisions, '--', file);
    for (const [, a, n = 1, b, m = 1] of patch.matchAll(/^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@/gm)) {
      count(removed, old, a, n);
      count(added, current, b, m);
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
  const missing = reason && !explained(body);
  return { growth, product, budget, remove, reason, missing };
}

export function measure(base, head, body) {
  const before = inventory(base), after = inventory(head);
  const { added, removed } = changes(before, after, base, head);
  const cost = policy(before, after, body);
  const churn = added.tests + removed.tests;
  return { before, after, added, removed, ...cost, churn, warn: churn >= 100 || cost.reason };
}

export function requiredChange({ remove, missing }) {
  if (remove) return `Remove at least ${remove} low-value test line${remove === 1 ? '' : 's'}. ` +
    'A "Test cost:" line cannot waive the limit.';
  if (missing) return 'Include a "Test cost:" line in the PR description explaining the risk and why cheaper coverage falls short.';
  return '';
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
  const diff = base && measure(base, head, pr?.body);
  const report = ['Project: ' + describe(diff ? diff.after : inventory(head))];
  const warn = head ? '::warning::' : 'Warning: ';
  const error = head ? '::error::' : 'Error: ';
  if (diff) {
    const { before, added, removed, growth, product, budget } = diff;
    report.unshift('Base: ' + describe(before));
    report.push(`Tests +${added.tests}/-${removed.tests} (net ${growth}), production net ${product}. ` +
      `Production growth allows ${budget} new test lines.`);
    if (diff.warn) {
      report.push(warn + 'Review test cost. Check for duplicate cases and reusable fixtures.');
    }
    if (diff.remove || (pr && diff.missing)) {
      report.push(error + requiredChange(diff));
      process.exitCode = 1;
    } else if (diff.missing && !head) {
      report.push(requiredChange(diff));
    }
  }
  console.log(report.join('\n'));
  if (head && process.env.GITHUB_STEP_SUMMARY) {
    const summary = report.join('\n\n')
      .replaceAll('::warning::', '⚠️ **Warning** ')
      .replaceAll('::error::', '🚫 **Error** ');
    appendFileSync(process.env.GITHUB_STEP_SUMMARY, '### 🧪 Test cost\n\n' + summary + '\n');
  }
}

if (fileURLToPath(import.meta.url) === process.argv[1]) main(process.argv.slice(2));
