// SPDX-License-Identifier: GPL-2.0-or-later
// Replay a simulated run using the TypeScript client's own tags and matching.
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { Client } from '../../data/pqp/client.ts'
import { commands } from '../../data/pqp/bindings.ts'

const size = Number(process.argv[2])
const pairs = readFileSync(0)
assert([32, 64].includes(size))
assert(pairs.length && pairs.length % (2 * size) === 0)
const names = new Map(
    Object.entries(commands).map(([name, [sub, id]]) => [sub * 256 + id, name]),
)
let position = 0

const client = new Client(async (sent, accepts) => {
    const tag = new DataView(sent.buffer).getUint16(2, true)
    const expected = pairs.subarray(position, position + size)
    const reply = pairs.subarray(position + size, position + size * 2)
    assert.equal(expected.readUInt16LE(2), reply.readUInt16LE(2))
    expected.writeUInt16LE(tag, 2)
    reply.writeUInt16LE(tag, 2)
    assert(
        expected.equals(sent),
        'Request mismatch at report ' + position / (2 * size),
    )
    assert(accepts(reply))
    position += size * 2
    return reply
}, size)

await client.discover()
await client.describe()
while (position < pairs.length) {
    const start = position
    const name = names.get(pairs.readUInt16BE(start + 4))
    const result = await client.request(
        name,
        pairs.subarray(start + 8, start + 8 + pairs[start + 7]),
    )
    const offset = start + size
    assert.equal(result.pending, pairs[offset + 6] === 4)
    assert(
        pairs
            .subarray(offset + 8, offset + 8 + pairs[offset + 7])
            .equals(result.payload),
    )
    assert.equal(position, start + size * 2)
}
