// Design review for E04/E09. Read only. Verifies the design artifacts, never runs client code.
// Rebuild docs/index.html with docs/build-handbook.ps1 before running this file with Node.
import assert from 'node:assert/strict'
import { existsSync, readFileSync, readdirSync } from 'node:fs'
import { dirname, posix, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'

const root = fileURLToPath(new URL('../', import.meta.url))
const read = file => readFileSync(resolve(root, file), 'utf8').replaceAll('\r\n', '\n')
const markdown = dir => readdirSync(resolve(root, dir), { recursive: true })
  .filter(file => file.endsWith('.md'))
  .map(file => dir + '/' + file.replaceAll('\\', '/'))
const matrix = read('docs/architecture/module-test-matrix.md')
const architecture = read('docs/architecture/README.md')
const declaredModules = new Set()
for (const [, layer, names] of architecture.matchAll(/^\| `([a-z/]+)` \| ([^|]+) \|/gm)) {
  for (const [, name] of names.matchAll(/`([a-z-]+)`/g)) declaredModules.add(layer + '/' + name)
}
const modules = markdown('src').filter(file => file.endsWith('.contract.md'))
const layers = new Set()
const expectedCases = new Set()
const moduleIds = new Set()
const caseIds = new Set()
const featureIds = [...read('docs/product/desktop-feature-baseline.md')
  .matchAll(/^\| ((?:SYS|HOME|CONF|DATA|SET)-\d{2}) \|/gm)].map(match => match[1])
assert.equal(featureIds.length, new Set(featureIds).size, 'Duplicate feature ID')
assert.equal(featureIds.filter(id => id !== 'HOME-13').length, 28, 'Unexpected V5 feature count')
assert(featureIds.includes('HOME-13'), 'Missing desktop list editing extension')

function registerCase(file) {
  assert(matrix.includes('../../' + file + ')'), 'Missing from test matrix: ' + file)
  assert(!expectedCases.has(file), 'Duplicate case file: ' + file)
  expectedCases.add(file)
}

const registered = new Set()
for (const file of modules) {
  const path = posix.dirname(file).slice('src/'.length)
  const name = posix.basename(path)
  const layer = posix.dirname(path)
  assert.match(name, /^[a-z][a-z0-9]*(?:-[a-z0-9]+)*$/)
  assert(!['utils', 'common', 'misc', 'temp', 'manager'].includes(name), path)
  assert.equal(file, 'src/' + path + '/' + name + '.contract.md')
  const contract = read(file)
  const id = contract.match(/^# .+ · (M\d+)\n/)?.[1]
  assert(id && !moduleIds.has(id), 'Missing or duplicated module ID: ' + file)
  moduleIds.add(id)
  layers.add(layer)
  const unit = 'tests/' + path + '/' + name + '.unit-cases.md'
  const row = matrix.split('\n').find(line => line.startsWith('| ' + id + ' |'))
  assert(row?.includes('[' + path + '](../../' + file + ')') && row.includes('../../' + unit + ')'), file)
  assert(declaredModules.delete(path), 'Unlisted or duplicate module: ' + path)
  // A range such as HOME-01 至 HOME-12 represents every item between the endpoints.
  for (const [, prefix, start, end] of row.matchAll(/([A-Z]+)-(\d{2})(?: 至 \1-(\d{2}))?/g)) {
    for (let n = Number(start); n <= Number(end ?? start); n++) {
      registered.add(prefix + '-' + String(n).padStart(2, '0'))
    }
  }
  registerCase(unit)
  const test = read(unit)
  assert(contract.includes('/' + unit + ')') && test.includes('/' + file + ')'), 'Broken mirror: ' + path)
  const cases = [...test.matchAll(/^- (U\d+-\d+)　.+$/gm)]
  assert(cases.length >= 2, 'Missing success or failure design: ' + unit)
  for (const [, caseId] of cases) {
    assert(caseId.startsWith('U' + id.slice(1) + '-') && !caseIds.has(caseId), caseId)
    caseIds.add(caseId)
  }
  const layerCases = 'tests/' + layer + '/' + posix.basename(layer) + '.integration-cases.md'
  assert(read(layerCases).includes('](' + name + '/' + posix.basename(unit) + ')'), layerCases)
}
assert.deepEqual([...declaredModules], [], 'Missing module contract')
assert.deepEqual(registered, new Set(featureIds), 'Check coverage of feature IDs by module')
assert.equal(moduleIds.size, [...matrix.matchAll(/^\| M\d+ \|/gm)].length, 'Orphan module row')
for (const layer of layers) registerCase('tests/' + layer + '/' + posix.basename(layer) + '.integration-cases.md')

const edges = new Set()
for (const [, id, file, from, to] of matrix.matchAll(/^\| \[(B\d+)\]\(\.\.\/\.\.\/(tests\/boundaries\/[^)]+)\) \| ([a-z/]+) → ([a-z/]+) \|/gm)) {
  assert(layers.has(from) && layers.has(to) && from !== to, file)
  const direction = (from + '-to-' + to).replaceAll('/', '-')
  assert(!edges.has(direction), direction)
  edges.add(direction)
  assert.equal(file, 'tests/boundaries/' + id + '-' + direction + '.md')
  assert(read(file).startsWith('# ' + id + ' · ' + from + ' → ' + to + '\n'), file)
  registerCase(file)
}
assert.equal(edges.size, 14, 'Check all declared layer boundaries')
registerCase('tests/e2e/desktop-connection-recovery.md')
assert.deepEqual(expectedCases, new Set(markdown('tests')), 'Missing or orphaned test design')

let linkCount = 0
function verifyTarget(file, target) {
  if (target.startsWith('https://')) return
  const localPath = target.split('#')[0]
  if (localPath) assert(existsSync(resolve(root, dirname(file), localPath)), file + ' → ' + target)
  linkCount++
}
for (const file of ['README.md', 'AGENTS.md', ...markdown('docs'), ...modules, ...expectedCases]) {
  for (const [, target] of read(file).matchAll(/\]\(([^)\s]+)\)/g)) verifyTarget(file, target)
}
const html = read('docs/index.html')
const ids = [...html.matchAll(/ id="([^"]+)"/g)].map(match => match[1])
assert.equal(ids.length, new Set(ids).size, 'Duplicate handbook anchors')
for (const [, target] of html.matchAll(/href="([^"]+)"/g)) {
  if (target.startsWith('#')) assert(ids.includes(target.slice(1)), 'Broken anchor: ' + target)
  verifyTarget('docs/index.html', target)
}
assert(html.includes('id="naming"') && html.includes('NodeSelectionConfirmed'), 'Rebuild the handbook')
console.log('Design only: %d features, %d modules, %d unit cases, %d layers, %d boundaries, %d local references.',
  featureIds.length, modules.length, caseIds.size, layers.size, edges.size, linkCount)
