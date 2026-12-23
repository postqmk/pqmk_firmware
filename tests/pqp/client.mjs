import { frame, Client } from '../../data/pqp/client.ts'
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { gzipSync } from 'node:zlib'
const vectors = JSON.parse(
    readFileSync(new URL('./vectors.json', import.meta.url)),
)
for (const size of [32, 64, 512]) {
    for (const [command, tag, data, expected] of vectors) {
        assert.equal(
            Buffer.from(
                frame(size, tag, command, Buffer.from(data, 'hex')),
            ).toString('hex'),
            expected.padEnd(size * 2, '0'),
        )
    }
    const doc = {
        schema: [1, 0],
        subsystems: [
            { id: 0, version: [1, 0] },
            {
                id: 2, version: [1, 0],
                blobs: [{ id: 0, format: 'map-v1' }, { id: 2, format: 'backup-v2' }],
            },
            { id: 8, version: [2, 0] },
        ],
    }
    const raw = Buffer.from(JSON.stringify(doc))
    const compressed = gzipSync(raw)
    const digest = new Uint8Array(
        await crypto.subtle.digest('SHA-256', compressed),
    )
    const staged = Buffer.from('123456789')
    let prompted = false
    let token
    const client = new Client(async (request, accepts) => {
        const reply = Buffer.alloc(size)
        reply.set(request.subarray(0, 6))
        reply[1] = 1
        assert(accepts(reply))
        if (request[5] === 0) {
            reply[7] = 22
            reply[8] = 1
            reply.writeUInt16LE(size, 10)
            reply[12] = 1
            reply[13] = 24
            reply.writeUInt32LE(2048, 14)
            reply.set(digest.slice(0, 12), 18)
        } else if (request[5] === 1)
            reply.set([19, 255, 255, 3, 5, 0, 1, 0, 0, 0, 2, 1, 0, 0, 0, 8, 2, 0, 0, 0], 7)
        else if (request[5] === 11) assert.equal(request[10], 9)
        else if (request[5] === 12)
            assert.deepEqual(Buffer.from(request.slice(10, 19)), staged)
        else if (request[5] === 13) {
            assert.equal(Buffer.from(request).readUInt16LE(8), 0x29b1)
            token = request.slice(10, 14)
            reply[6] = 4
        } else if (request[5] === 10) {
            assert.deepEqual(request.slice(8, 12), token)
            if (!prompted) reply.set([4, 1, 1], 6)
        } else if (request[5] === 2 && request[9] === 1)
            reply.set([10, 9, 0, 0, 0, 9, 0, 0, 0, 0, 1], 7)
        else if (request[5] === 2)
            reply.set(
                [10, compressed.length, 0, 0, 0, raw.length, 0, 0, 0, 1, 1],
                7,
            )
        else {
            const offset = Buffer.from(request).readUInt32LE(10)
            reply[7] = request[14]
            reply.set(
                (request[9] === 1 ? staged : compressed).slice(
                    offset,
                    offset + reply[7],
                ),
                8,
            )
        }
        return reply
    }, size)
    await client.discover()
    assert.deepEqual(await client.describe(), doc)
    for (const [sub, id, reason] of [[8, 0, /subsystem/], [2, 2, /format/]]) {
        await assert.rejects(client.blob(sub, id), reason)
        await assert.rejects(client.upload(sub, id, staged, assert.fail), reason)
    }
    const input = Buffer.from(staged)
    const uploading = client.upload(2, 0, input, () => {
        prompted = true
    })
    input.fill(0) // Buffer.slice() would alias the next use of the caller's storage.
    await uploading
    assert(prompted)
    assert.equal(client.cooldownMs, 2000)
}

// Let the simulated user take 40 seconds on a board configured for 60.
const slow = new Client(assert.fail, 32)
const timing = Buffer.alloc(8)
timing.writeUInt32LE(60000)
timing.writeUInt32LE(3750, 4)
let elapsed = 0
let prompts = 0
slow.request = async (cmd) => {
    if (cmd === 'watch') return { pending: true, payload: timing }
    assert.equal(cmd, 'confirm_status')
    return { pending: elapsed < 40000, payload: Uint8Array.of(1) }
}
const sleep = globalThis.setTimeout
try {
    globalThis.setTimeout = (resolve, ms) => {
        elapsed += ms
        resolve()
    }
    await slow.confirm('watch', () => ++prompts)
    assert.equal(elapsed, 40000)
    assert.equal(prompts, 1)
    assert.equal(slow.cooldownMs, 3750)
    slow.request = async () => ({ pending: true, payload: Uint8Array.of(1) })
    await assert.rejects(slow.confirm('watch', assert.fail), /Do not confirm/)
} finally {
    globalThis.setTimeout = sleep
}
