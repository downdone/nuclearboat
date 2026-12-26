// Offline contract check for one pinned local build. Never loads user profiles or enables a proxy.
import assert from 'node:assert/strict'
import { spawn, spawnSync } from 'node:child_process'
import { createHash, randomBytes } from 'node:crypto'
import { mkdtempSync, readFileSync, rmSync } from 'node:fs'
import { request } from 'node:http'
import { tmpdir } from 'node:os'
import { join, resolve } from 'node:path'
import { setTimeout as delay } from 'node:timers/promises'

const lock = JSON.parse(readFileSync(new URL('../core/mihomo.lock.json', import.meta.url)))
assert.equal(process.platform, 'win32', 'Requires Windows')
const exe = resolve(process.env.MIHOMO_ROOT || lock.sourceRoot, lock.relativePath)
assert.equal(createHash('sha256').update(readFileSync(exe)).digest('hex'), lock.sha256, 'Unrecognized binary')
const token = randomBytes(32).toString('hex')
const home = mkdtempSync(join(tmpdir(), 'nuclearboat-contract-'))
const env = { SystemRoot: process.env.SystemRoot, TEMP: home, TMP: home, USERPROFILE: home, LOCALAPPDATA: home, APPDATA: home }
const opts = { cwd: home, windowsHide: true, env }
const config = {
  'external-controller': '127.0.0.1:0', secret: token,
  'allow-lan': false, 'mixed-port': 0, port: 0, 'socks-port': 0,
  'geo-auto-update': false, mode: 'rule', 'log-level': 'info',
  tun: { enable: false }, dns: { enable: false }, profile: { 'store-selected': false },
  'proxy-groups': [
    { name: 'NB-SELECT', type: 'select', proxies: ['REJECT', 'REJECT-DROP'], 'empty-fallback': 'REJECT' },
    { name: 'GLOBAL', type: 'select', proxies: ['NB-SELECT'], 'empty-fallback': 'REJECT' }
  ],
  rules: ['MATCH,NB-SELECT']
}
const args = ['-d', home, '-f', '-']
function run(args, input = '') {
  const check = spawnSync(exe, args, { ...opts, input, encoding: 'utf8', timeout: 8000 })
  if (check.error) throw check.error
  return check
}
let child, stopped, port
let logs = ''
function readLog(chunk) {
  logs = (logs + chunk.toString()).slice(-8192)
  const match = logs.match(/RESTful API listening at: 127\.0\.0\.1:(\d+)\b/)
  if (match) port = Number(match[1])
}
function api(path, method = 'GET', data, expected = 200, auth = true) {
  const body = data === undefined ? '' : JSON.stringify(data)
  return new Promise((accept, reject) => {
    const headers = { 'Content-Type': 'application/json', 'Content-Length': Buffer.byteLength(body) }
    if (auth) headers.Authorization = 'Bearer ' + token
    const req = request({ host: '127.0.0.1', port, path, method, headers, agent: false }, res => {
      let bytes = ''
      res.setEncoding('utf8')
      res.on('data', chunk => { bytes += chunk })
      res.on('error', reject)
      res.on('end', () => {
        try {
          assert.equal(res.statusCode, expected, method + ' ' + path + ' returned ' + res.statusCode)
          accept(bytes ? JSON.parse(bytes) : undefined)
        } catch (e) { reject(e) }
      })
    })
    req.setTimeout(2000, () => req.destroy(new Error('Local controller timeout')))
    req.on('error', reject)
    req.end(body)
  })
}
async function checkInbound(mode, client = 0, server = 0) {
  const cfg = await api('/configs')
  assert.equal(cfg.mode, mode)
  for (const key of ['port', 'mixed-port', 'socks-port', 'redir-port', 'tproxy-port']) assert.equal(cfg[key], 0, key)
  assert.equal(cfg['allow-lan'], false)
  assert.equal(cfg.tun.enable, false)
  assert.deepEqual(cfg['tcp-half-close-timeout'], { client, server })
}
try {
  const version = run(['-v'])
  assert.equal(version.status, 0)
  assert.ok(version.stdout.includes([lock.version, lock.os, lock.arch, 'with', lock.go].join(' ')))
  for (const tag of lock.tags) assert.ok(version.stdout.includes(tag))
  console.log('OK  sha256, -v:', version.stdout.split(/\r?\n/)[0])
  const input = JSON.stringify(config)
  assert.equal(run(['-t', ...args], input).status, 0)
  const invalid = JSON.stringify({ ...config, 'tcp-half-close-timeout': { client: -1 } })
  assert.equal(run(['-t', ...args], invalid).status, 1)
  console.log('OK  -t -f - accepts fixture, rejects invalid timeout')
  child = spawn(exe, args, { ...opts, timeout: 15000 })
  stopped = new Promise(resolve => child.once('close', resolve))
  child.stdout.on('data', readLog)
  child.stderr.on('data', readLog)
  let failure
  child.on('error', e => { failure = e })
  child.stdin.on('error', e => { failure = e })
  child.stdin.end(input)
  for (let i = 0; !port && !failure && child.exitCode === null && i < 100; i++) await delay(50)
  if (failure) throw failure
  assert.ok(port && port < 65536, 'No loopback controller address')
  await api('/version', 'GET', undefined, 401, false)
  assert.equal((await api('/version')).version, lock.version)
  await checkInbound('rule')
  assert.deepEqual((await api('/proxies/GLOBAL')).all, ['NB-SELECT'])
  assert.equal((await api('/rules')).rules.at(-1).proxy, 'NB-SELECT')
  console.log('OK  local controller auth, no proxy listeners, rule and GLOBAL binding')
  const selector = '/proxies/NB-SELECT'
  await api(selector, 'PUT', { name: 'REJECT-DROP' }, 204)
  assert.equal((await api(selector)).now, 'REJECT-DROP')
  await api(selector, 'PUT', { name: 'NOT-A-MEMBER' }, 400)
  assert.equal((await api(selector)).now, 'REJECT-DROP')
  for (const mode of ['global', 'direct', 'rule']) {
    await api('/configs', 'PATCH', { mode }, 204)
    await checkInbound(mode)
  }
  console.log('OK  selection, invalid selection retained, global/direct/rule')
  const replacement = { ...config, 'tcp-half-close-timeout': { client: 300, server: 30 } }
  replacement['proxy-groups'][0]['default-selected'] = 'REJECT-DROP'
  await api('/configs?force=false', 'PUT', { payload: JSON.stringify(replacement) }, 204)
  await checkInbound('rule', 300, 30)
  assert.equal((await api(selector)).now, 'REJECT-DROP')
  await api('/configs?force=false', 'PUT', { payload: invalid }, 400)
  await checkInbound('rule', 300, 30)
  await api('/configs?force=false', 'PUT', { payload: input }, 204)
  await checkInbound('rule')
  assert.equal((await api(selector)).now, 'REJECT')
  console.log('OK  reload, default-selected, invalid payload retained, restore')
} finally {
  if (child) {
    if (child.exitCode === null) child.kill()
    await stopped
  }
  rmSync(home, { recursive: true, force: true, maxRetries: 3 })
}
