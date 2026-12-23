// SPDX-License-Identifier: GPL-2.0-or-later
// Supply one report exchange that filters unrelated input using accepts.
import { blobFormats, commands, status } from './bindings.ts'

export type Exchange = (
    report: Uint8Array,
    accepts: (r: Uint8Array) => boolean,
) => Promise<Uint8Array>
export type Command = keyof typeof commands
type Entry = { id: number; version: [number, number]; capabilities: number }
const view = (p: Uint8Array) =>
    new DataView(p.buffer, p.byteOffset, p.byteLength)

export function frame(
    size: number,
    tag: number,
    cmd: Command,
    data: Uint8Array,
) {
    if (size < 32 || data.length > Math.min(255, size - 8))
        throw Error('Invalid report length')
    const [sub, id] = commands[cmd]
    const p = new Uint8Array(size)
    p.set([0xf1, 0, tag & 255, tag >> 8, sub, id, 0, data.length])
    p.set(data, 8)
    return p
}

export class Client {
    readonly exchange: Exchange
    readonly size: number
    readonly directory = new Map<number, Entry>()
    private outstanding = new Set<number>()
    private digest = new Uint8Array(12)
    private chunk = 0
    private formats?: Map<string, string>
    window = 1
    capacity = 0
    cooldownMs = 2000

    constructor(exchange: Exchange, size: number) {
        this.exchange = exchange
        this.size = size
    }

    async request(cmd: Command, data: Uint8Array = new Uint8Array()) {
        if (this.outstanding.size >= this.window) throw Error('Window full')
        let tag: number
        do {
            tag = crypto.getRandomValues(new Uint16Array(1))[0]!
        } while (this.outstanding.has(tag))
        const subsystem = commands[cmd][0]
        if (subsystem && this.directory.get(subsystem)?.version[0] !== 1)
            throw Error('Unknown subsystem')
        const p = frame(this.size, tag, cmd, data)
        const accepts = (r: Uint8Array) =>
            r.length === p.length &&
            r[0] === 0xf1 &&
            r[1] === 1 &&
            view(r).getUint32(2, true) === view(p).getUint32(2, true)
        this.outstanding.add(tag)
        try {
            const r = await this.exchange(p, accepts)
            if (!accepts(r) || r[7]! > r.length - 8)
                throw Error('Malformed reply')
            if (r[6] !== 0 && r[6] !== 4)
                throw Error(status[r[6]!] ?? 'Unknown status')
            return { pending: r[6] === 4, payload: r.slice(8, 8 + r[7]!) }
        } finally {
            this.outstanding.delete(tag)
        }
    }

    async read(cmd: Command, data?: Uint8Array) {
        const reply = await this.request(cmd, data)
        if (reply.pending) throw Error('Unexpected pending request')
        return reply.payload
    }

    async discover() {
        this.directory.clear()
        this.cooldownMs = 2000
        this.formats = undefined
        const hello = await this.read('hello')
        if (
            hello.length !== 22 ||
            hello[0] !== 1 ||
            view(hello).getUint16(2, true) !== this.size ||
            !hello[4] ||
            !hello[5] ||
            hello[5] > this.size - 8
        )
            throw Error('Incompatible HELLO')
        this.window = hello[4]
        this.chunk = hello[5]
        this.capacity = view(hello).getUint32(6, true)
        this.digest.set(hello.slice(10))
        let previous = -1
        for (let cursor = 0; cursor !== 65535;) {
            const page = await this.read(
                'subsystems',
                Uint8Array.of(cursor, cursor >> 8),
            )
            const next = view(page).getUint16(0, true)
            const n = page[2]!,
                width = page[3]!
            if (
                !n ||
                width < 5 ||
                page.length !== 4 + n * width ||
                (next !== 65535 && next !== cursor + n)
            )
                throw Error('Invalid directory')
            for (let off = 4; off < page.length; off += width) {
                const id = page[off]!
                if (id <= previous) throw Error('Invalid subsystem order')
                this.directory.set(id, {
                    id,
                    version: [page[off + 1]!, page[off + 2]!],
                    capabilities: view(page).getUint16(off + 3, true),
                })
                previous = id
            }
            cursor = next
        }
        if (this.directory.get(0)?.version[0] !== 1)
            throw Error('Incompatible Core')
        return this.directory
    }

    private async checkBlob(sub: number, id: number) {
        if (!sub) return
        if (this.directory.get(sub)?.version[0] !== 1)
            throw Error('Unsupported blob subsystem')
        const key = `${sub}:${id}`
        const expected = blobFormats[key as keyof typeof blobFormats]
        if (!expected) return
        if (!this.formats) await this.describe()
        if (this.formats?.get(key) !== expected)
            throw Error('Incompatible blob format')
    }

    async blob(sub: number, id: number) {
        if (!this.chunk) throw Error('Call discover first')
        await this.checkBlob(sub, id)
        const info = await this.read('blob_info', Uint8Array.of(sub, id))
        if (info.length < 10) throw Error('Short blob header')
        const size = view(info).getUint32(0, true),
            decoded = view(info).getUint32(4, true)
        if (size > 1048576 || decoded > 1048576 || !(info[9]! & 1))
            throw Error('Invalid blob')
        const bytes = new Uint8Array(size)
        for (let offset = 0; offset < size; offset += this.chunk) {
            const n = Math.min(this.chunk, size - offset)
            const p = Uint8Array.of(sub, id, 0, 0, 0, 0, n)
            view(p).setUint32(2, offset, true)
            const data = await this.read('blob_read', p)
            if (data.length !== n) throw Error('Short chunk')
            bytes.set(data, offset)
        }
        return { bytes, decoded, encoding: info[8] }
    }

    async confirm(
        cmd: Command,
        prompt: () => void,
        prefix = new Uint8Array(),
        expected?: Uint8Array,
    ) {
        const token = crypto.getRandomValues(new Uint8Array(4))
        if (!token.some(Boolean)) throw Error('Invalid confirmation token')
        const data = new Uint8Array(prefix.length + 4)
        data.set(prefix)
        data.set(token, prefix.length)
        const { pending, payload } = await this.request(cmd, data)
        if (!pending) throw Error('Expected physical confirmation')
        if (payload.length && payload.length !== 8)
            throw Error('Invalid confirmation timing. Do not confirm.')
        const timeoutMs = payload.length ? view(payload).getUint32(0, true) : 30000
        this.cooldownMs = payload.length ? view(payload).getUint32(4, true) : 2000
        if (expected) {
            const { bytes } = await this.blob(0, 1)
            if (
                expected.length !== bytes.length ||
                !expected.every((v, i) => v === bytes[i])
            )
                throw Error('Staged content differs. Do not confirm.')
        }
        let asked = false
        // Leave five seconds for the keyboard to report its final status.
        const polls = Math.ceil(timeoutMs / 100) + 50
        for (let poll = 0; poll < polls; ++poll) {
            const reply = await this.request('confirm_status', token)
            if (!reply.pending) return
            if (!asked && reply.payload[0] === 1) {
                prompt()
                asked = true
            }
            await new Promise((resolve) => setTimeout(resolve, 100))
        }
        throw Error('Confirmation status unknown. Do not confirm or retry.')
    }

    async upload(
        sub: number,
        id: number,
        data: Uint8Array,
        prompt: () => void,
    ) {
        if (!data.length || data.length > Math.min(this.capacity, 65535))
            throw Error('Invalid upload length')
        const bytes = Uint8Array.from(data)
        await this.checkBlob(sub, id)
        await this.read(
            'blob_begin',
            Uint8Array.of(sub, id, bytes.length, bytes.length >> 8),
        )
        const step = Math.min(this.size - 8, 255) - 2
        for (let offset = 0; offset < bytes.length; offset += step) {
            const part = bytes.subarray(offset, offset + step)
            const packet = new Uint8Array(part.length + 2)
            view(packet).setUint16(0, offset, true)
            packet.set(part, 2)
            await this.read('blob_write', packet)
        }
        let crc = 0xffff
        for (const byte of bytes) {
            crc ^= byte << 8
            for (let bit = 0; bit < 8; ++bit)
                crc = ((crc << 1) ^ (crc & 0x8000 ? 0x1021 : 0)) & 0xffff
        }
        await this.confirm(
            'blob_commit',
            prompt,
            Uint8Array.of(crc, crc >> 8),
            bytes,
        )
    }

    async describe() {
        try {
            return await this.description()
        } catch {
            await this.discover()
            return this.description()
        }
    }

    private async description() {
        const { bytes, decoded, encoding } = await this.blob(0, 0)
        const hash = new Uint8Array(
            await crypto.subtle.digest('SHA-256', bytes),
        )
        if (!this.digest.every((v, i) => hash[i] === v))
            throw Error('Wrong description digest')
        const raw = new Uint8Array(decoded)
        if (encoding === 1) {
            const reader = new Blob([bytes])
                .stream()
                .pipeThrough(new DecompressionStream('gzip'))
                .getReader()
            let pos = 0
            for (;;) {
                const { value, done } = await reader.read()
                if (done) break
                if (pos + value.length > decoded) {
                    await reader.cancel()
                    throw Error('Oversized description')
                }
                raw.set(value, pos)
                pos += value.length
            }
            if (pos !== decoded) throw Error('Short description')
        } else if (encoding === 0 && decoded === bytes.length) raw.set(bytes)
        else throw Error('Invalid encoding')
        const doc = JSON.parse(
            new TextDecoder('utf-8', { fatal: true }).decode(raw),
        )
        const entries = doc.subsystems as Entry[]
        if (
            doc.schema[0] !== 1 ||
            entries.length !== this.directory.size ||
            new Set(entries.map((s) => s.id)).size !== entries.length ||
            entries.some(
                (s) =>
                    s.version.join('.') !==
                    this.directory.get(s.id)?.version.join('.'),
            )
        )
            throw Error('Incompatible description')
        const formats = new Map<string, string>()
        for (const entry of doc.subsystems) {
            if (entry.version[0] !== 1) continue
            for (const blob of entry.blobs ?? []) {
                const key = `${entry.id}:${blob.id}`
                if (formats.has(key)) throw Error('Duplicate blob')
                formats.set(key, blob.format)
            }
        }
        this.formats = formats
        return doc
    }
}
