// SPDX-License-Identifier: MPL-2.0
// Run only from a trusted checkout of main. Never load files from the PR.
import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { setTimeout as wait } from 'node:timers/promises';
import { fileURLToPath } from 'node:url';
import { allowance, explained, limit, measure, requiredChange } from './check-test-cost.mjs';

const marker = '<!-- deneb-test-cost -->';
const reviewMarker = '<!-- deneb-test-cost-review -->';
const refresh = '- [ ] 🔄 **Re-run test cost**';
const isActions = user => user?.login === 'github-actions[bot]' && user.id === 41898282;
const repo = 'https://github.com/jatmn/Deneb';

export function requestNumber(event) {
  if (!event.issue) return event.number;
  const { issue, comment, changes } = event;
  if (event.action !== 'edited' || !issue.pull_request || issue.state !== 'open' ||
      !isActions(comment?.user)) return;
  const normalize = body => body?.replaceAll('\r\n', '\n').trimEnd();
  const before = normalize(changes?.body?.from);
  if (!before?.startsWith(marker + '\n') || !before.endsWith('\n' + refresh)) return;
  const after = normalize(comment.body);
  const expected = before.slice(0, -refresh.length) + refresh.replace('[ ]', '[x]');
  if (after?.replace('[X]', '[x]') === expected) return issue.number;
}

function verdict(diff) {
  if (requiredChange(diff)) return 'CHANGES_REQUESTED';
  if (diff.warn || diff.growth < 0) return 'ADVISORY';
  if (diff.churn || diff.added.production || diff.removed.production) return 'PASS';
  return 'NO_CHANGES';
}

function headline(state, diff) {
  if (state === 'CHANGES_REQUESTED') return '🚫 CHANGES REQUESTED';
  if (state === 'NO_CHANGES') return 'ℹ️ No measured changes';
  if (state === 'PASS') return '✅ No explanation required';
  if (diff.reason) return '📝 Explanation provided';
  return diff.growth < 0 ? '🧹 Cleanup' : '⚠️ Review test churn';
}

function limitStatus({ tests, production }, room) {
  if (room < 0) return '🚫 Over limit';
  if (!production) return 'ℹ️ Ratio unavailable';
  return 100 * tests > (limit - 1) * production ? '⚠️ Near limit' : '✅ Within limit';
}

const count = n => n.toLocaleString('en-US');
const signed = n => (n > 0 ? '+' : '') + count(n);
const ratio = (tests, production) => production > 0 ? (100 * tests / production).toFixed(2) + '%' : 'n/a';

export function report(diff) {
  const { base, head } = diff.refs;
  const { before, after, added, removed, growth, product, churn, budget } = diff;
  const state = verdict(diff);
  const room = allowance(after.production) - after.tests;
  const highChurn = churn >= 100;
  const row = (name, category, net) => [
    name, count(before[category]), '+' + count(added[category]), '−' + count(removed[category]),
    signed(net), count(after[category]),
  ].join(' | ');
  const notes = [];
  if (requiredChange(diff)) notes.push('**Required change** — ' + requiredChange(diff));
  if (diff.reason && !diff.missing && !diff.remove) notes.push('Check the explanation against the risk and the existing fixtures.');
  if (growth < 0) notes.push('Verify the retained assertions still catch the recorded failure or unsafe action.');
  if (highChurn) notes.push('Review repeated setup, duplicate scenarios and avoidable waits.');
  return [
    marker,
    `<!-- test-cost state=${state} head=${head} base=${base} -->`,
    `### ${headline(state, diff)} · Test cost`,
    '',
    `Base [\`${base.slice(0, 8)}\`](${repo}/commit/${base}) · Head [\`${head.slice(0, 8)}\`](${repo}/commit/${head})`,
    '',
    '| Nonblank lines | Base | Added | Removed | Net | After merge |',
    '|:--|--:|--:|--:|--:|--:|',
    '| ' + row('🧪 Tests and fixtures', 'tests', growth) + ' |',
    '| ' + row('🛠️ Production', 'production', product) + ' |',
    `| Tests / production | ${ratio(before.tests, before.production)} | ${ratio(added.tests, added.production)} | — | ${ratio(growth, product)} | **${ratio(after.tests, after.production)}** |`,
    '',
    `${highChurn ? '⚠️ ' : ''}**Test churn** · ${count(churn)} test additions and deletions`,
    '',
    ...(notes.length ? ['#### 🔎 Reviewer checks', '', ...notes.map(note => '- ' + note), ''] : []),
    `#### 🎯 ${limit}% project limit`,
    '',
    `${limitStatus(after, room)} · **${ratio(after.tests, after.production)}** after merge · ` +
      `${count(Math.abs(room))} ${Math.abs(room) === 1 ? 'line' : 'lines'} ${room < 0 ? 'over' : 'remaining'} · ` +
      `${count(budget)} test lines allowed by production growth`,
    '',
    `[Policy](${repo}/blob/main/CONTRIBUTING.md#test-cost) · Counts estimate source size. They do not measure executed lines or prove a test catches a regression. ` +
      `[Host mutations](${repo}/actions/workflows/mutants.yml) exercise selected faults on main. This report does not rerun required CI.`,
    '',
    'If `main` has advanced since this base, refresh the report.',
    '',
    refresh,
  ].join('\n');
}

function* markedEntries(api, path, prefix) {
  for (let page = 1; ; page++) {
    const entries = api(`${path}?per_page=100&page=${page}`);
    for (const entry of entries) {
      if (isActions(entry.user) && entry.body?.startsWith(prefix + '\n')) yield entry;
    }
    if (entries.length < 100) return;
  }
}

export function publish(api, pr, diff, manual = false) {
  const comments = `issues/${pr.number}/comments`;
  const [existing] = markedEntries(api, comments, marker);
  const show = !diff || manual || existing || explained(pr.body) || verdict(diff) !== 'NO_CHANGES';
  if (show) {
    const body = diff ? report(diff) :
      marker + '\n⚠️ Test cost unavailable until the merge conflict is resolved.\n\n' + refresh;
    if (!existing) api(comments, 'POST', { body });
    else if (existing.body !== body) api(`issues/comments/${existing.id}`, 'PATCH', { body });
  }
  if (!diff) return;

  const reviews = `pulls/${pr.number}/reviews`;
  const active = [...markedEntries(api, reviews, reviewMarker)].filter(r => r.state === 'CHANGES_REQUESTED');
  const fix = requiredChange(diff);
  if (fix) {
    if (active.length || isActions(pr.user)) return;
    const review = api(reviews, 'POST', {
      event: 'REQUEST_CHANGES', commit_id: diff.refs.head,
      body: reviewMarker + '\n🚫 **Test cost** — ' + fix,
    });
    if (review.state !== 'CHANGES_REQUESTED' || review.commit_id !== diff.refs.head) {
      throw Error('GitHub did not confirm the test cost review on this commit');
    }
  } else {
    for (const review of active) {
      api(`${reviews}/${review.id}/dismissals`, 'PUT', { message: '✅ The test cost requirement is satisfied.' });
    }
  }
}

const run = (command, args) => execFileSync(command, args, { encoding: 'utf8', maxBuffer: 32 * 1024 * 1024 }).trim();
function github(path, method = 'GET', fields = {}) {
  const options = Object.entries(fields).flatMap(([key, value]) => ['-f', key + '=' + value]);
  return JSON.parse(run('gh', ['api', 'repos/jatmn/Deneb/' + path, '-X', method, ...options]));
}

export function matches(api, pr, { merge, base, head }) {
  // The PR's recorded base SHA can lag a rebuilt merge. Check its first
  // parent against the live branch, including after measuring the trees.
  return pr.state === 'open' && pr.base.ref === 'main' && pr.mergeable === true &&
    pr.merge_commit_sha === merge && pr.head.sha === head &&
    api('git/ref/heads/main').object.sha === base;
}

async function main() {
  const event = JSON.parse(readFileSync(process.env.GITHUB_EVENT_PATH, 'utf8'));
  const number = requestNumber(event);
  if (!Number.isSafeInteger(number) || number < 1) return;
  const current = () => github('pulls/' + number);
  // GitHub can rebuild the merge against a newer base after the event.
  for (let attempt = 0; attempt < 5; attempt++) {
    if (attempt) await wait(3000);
    const pr = current();
    if (pr.state !== 'open' || pr.base.ref !== 'main') return;
    if (pr.mergeable === false) return publish(github, pr, null);
    if (!pr.mergeable) continue;
    try {
      run('git', ['-c', 'credential.helper=!gh auth git-credential', 'fetch', '--no-tags',
        '--no-recurse-submodules', '--depth=2', 'origin', `refs/pull/${number}/merge`]);
    } catch (error) {
      if (attempt === 4) throw error;
      continue;
    }
    const [merge, base, head] = run('git', ['rev-parse', 'FETCH_HEAD', 'FETCH_HEAD^1', 'FETCH_HEAD^2']).split('\n');
    const refs = { merge, base, head };
    if (!matches(github, pr, refs)) continue;
    const diff = { ...measure(base, merge, pr.body), refs };
    const live = current();
    if (!matches(github, live, refs) || explained(pr.body) !== explained(live.body)) continue;
    return publish(github, live, diff, Boolean(event.issue));
  }
  throw Error('No current GitHub merge was available for the test cost report');
}

if (fileURLToPath(import.meta.url) === process.argv[1]) await main();
