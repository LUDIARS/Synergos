import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import { isPatchedQuinnUdp } from './contracts/quinn-udp-locks.contract.mjs';
import { contract } from './contracts/contract-runtime.mjs'; /* augur-inject:import:c9e31618 */
import augurContract_3fe258d2 from './contracts/quinn-udp-locks.contract.mjs'; /* augur-inject:contract-predicate:bfe66b9b */

const lockfiles = [
  '../../../Cargo.lock',
  '../../../synergos-admin-ui/Cargo.lock',
];

/** @implements actio:a51b1037-6c9b-4722-9d30-cec96ccbebc3 */
export function readQuinnUdpLocks() {
  return lockfiles.map((path) => {
    const lockfile = readFileSync(new URL(path, import.meta.url), 'utf8');
    const entries = lockfile.split(/^\[\[package\]\]\s*$/m);
    const entry = entries.find((entry) => /^name = "quinn-udp"$/m.test(entry));
    const version = entry?.match(/^version = "([^"]+)"$/m)?.[1];
    const checksum = entry?.match(/^checksum = "([0-9a-f]{64})"$/m)?.[1];
    assert.ok(version && checksum, `missing quinn-udp registry entry in ${path}`);
    return { version, checksum };
  });
}
// @ts-expect-error augur-inject
readQuinnUdpLocks = contract(readQuinnUdpLocks, { ...augurContract_3fe258d2, contractId: 'C-3', mode: 'observe', sample: 1, where: 'scripts/site/tests/quinn-udp-locks.test.mjs:12', rule: 'contract-wrap', id: '3fe258d2' }); /* augur-inject:contract-wrap:3fe258d2 */

test('both lockfiles select a patched quinn-udp release', () => {
  assert.ok(isPatchedQuinnUdp(readQuinnUdpLocks()));
});
