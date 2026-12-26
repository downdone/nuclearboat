// D28.4 · 从正式开发顺序和逐项记录导出可回查的范围表。不能从存在文件推断正式发行通过。
// 验证入口 node tools/check-controlled-milestone.mjs，先执行 export-controlled-acceptance.ps1。
import { readFileSync, writeFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import assert from 'node:assert/strict';

const read = path => readFileSync(path, 'utf8').replaceAll('\r\n', '\n');
const schedule = read('docs/product/delivery-sequence.md');
const records = read('docs/product/acceptance.md');
const gallery = read('out/controlled-acceptance.html');
const coverage = read('docs/product/controlled-release-joint-checks.md');
const rows = new Map();
for (const line of schedule.split('\n').filter(l => l.startsWith('| <strong id='))) {
    const [label, input, gates] = line.split(' | ');
    const [, anchor, id, name] = label.match(/id="([^"]+)">(D\d+\.\d+)<\/strong>　(.+?)<br>/);
    const dependencies = [...input.matchAll(/\[(D\d+\.\d+)\]/g)].map(m => m[1]);
    assert(!rows.has(id), 'Duplicate ' + id);
    rows.set(id, { anchor, name, dependencies, gates: gates.split('<br>').at(-1).replace(/ \|$/, '')
        .replace(/\[([^\]]+)\]\([^)]+\)/g, '$1').replaceAll('　', ' ') });
}
assert.equal(rows.size, 97);
const seen = new Set();
function visit(id, parents = []) {
    assert(rows.has(id) && !parents.includes(id), 'Invalid dependency ' + id);
    if (seen.has(id)) return;
    for (const child of rows.get(id).dependencies) visit(child, [...parents, id]);
    seen.add(id);
}
for (const id of rows.keys()) visit(id);
const combinations = coverage.split('\n').filter(l => /^\| \d\d　/.test(l));
assert.equal(combinations.length, 15);
const images = [...gallery.matchAll(/<em>(D\d+\.\d+)<\/em>.*?<small>(\d+) 张<\/small>/g)];
const captured = new Map(images.map(m => [m[1], Number(m[2])]));
assert.equal(captured.size, 36);
const sections = records.split('\n## ');
const summary = [];
let count = 0;
for (const [id, row] of rows) {
    const notes = sections.filter(section => section.startsWith(id + '　'));
    assert(notes.length, 'No acceptance section ' + id);
    const archive = notes.map(note => 'L' + records.slice(0, records.indexOf('## ' + note)).split('\n').length);
    const n = captured.get(id);
    if (n) {
        const xml = read('out/' + id + '-windows.xml');
        assert(notes.some(note => note.includes('· ' + id + ' 受控验收通过**')));
        assert(!xml.includes('type="fail"') && !xml.includes('type="skip"') && n % 2 === 0);
        assert.equal((xml.match(/PNG native-/g) || []).length, n);
        count += n;
    }
    const scope = id === 'D05.3' ? '替身已验，虚拟机待验' : n ? '本轮受控 · ' + n + ' 张' : '既有分支';
    summary.push('| [' + id + '](../docs/product/delivery-sequence.md#' + row.anchor + ') ' + row.name +
        ' | ' + (row.dependencies.join('、') || '—') + ' | ' + row.gates + ' | ' + scope + ' · ' +
        archive.map(line => '[记录](../docs/product/acceptance.md#' + line + ')').join('、') + ' |');
}
assert.equal(count, 550);
const suites = {'full-sdk': 44, 'full-desktop': 138, loop: 4, endpoint: 4, receiver: 1};
for (const [name, total] of Object.entries(suites)) {
    assert(read('out/D28.4-' + name + '.log').includes('100% tests passed, 0 tests failed out of ' + total + '\n'), name);
}
const file = 'nuclearboat-20261226-windows-x64-preview.zip';
const digest = createHash('sha256').update(readFileSync('out/' + file)).digest('hex');
assert.equal(read('out/' + file + '.sha256').trim(), digest + '  ' + file);
const header = [
    '# nuclearboat　Windows x64 受控预览核对表',
    '本表核对 97 个计划编号及其递归前置。60 项沿用前期分支记录，36 项本轮通过受控验证，D05.3 保留虚拟机验收。正式发行尚未签收。',
    '每行的测试编号表示计划要求，实际覆盖范围以对应记录及[15 组跨步骤核对](../docs/product/controlled-release-joint-checks.md)为准。涉及外部系统的替身结果不能证明实机行为。',
    '[便携 ZIP](' + file + ') · [550 张双语原图](controlled-acceptance.html) · [逐项原始记录](../docs/product/acceptance.md)',
    'SHA-256　' + digest,
    '本次回归通过桌面 138 项、SDK 44 项、锁定内核回环 4 项、独立端点 4 项和演示接收端点 1 项。套件有共用用例。程序包只使用演示网络和包内数据。',
].join('\n\n');
writeFileSync('out/controlled-milestone.md', header + '\n\n| 步骤 | 直接前置 | 对应计划用例 | 核对范围 |\n| --- | --- | --- | --- |\n' + summary.join('\n') + '\n');
console.log(seen.size, 'steps,', combinations.length, 'joint checks,', captured.size, 'controlled,', count, 'images');
