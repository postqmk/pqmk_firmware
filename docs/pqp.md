# PQP: Post Quantum Protocol

::: warning
PQP 1.0 is experimental. The R87 Pro Tri Mode, Ducky One 3 SF and One 3 Full enable PQP by default. The [RK87 Tri-Mode and Sink87G RGB](../keyboards/royal_kludge/rk87/readme.md#pqp-over-usb) also enable PQP by default when built with mcc51. **Export VIA data before changing firmware.** First boot on a different storage format resets the dynamic map and macros. See [migration](#build-options-and-migration) and the [implementation log](#implementation-log).
:::

PQP is one protocol between a PQMK keyboard and a program on the computer. It replaces VIA, Vial-style extensions, SuperLumi's upload commands, the raw HID bootloader request and any other one-off raw HID command with a single set of rules for framing, discovery, bulk data, events and user consent.

## Goals

- **One protocol.** Keymaps, lighting, SuperLumi, wireless and power state, diagnostics and firmware restart all use the same framing and the same rules.
- **Works everywhere raw HID works today.** That means USB and the Royal Kludge 2.4 GHz dongle, which only forwards the existing raw HID interface in 32-byte reports. This is the main difference from XAP, which adds its own USB interface with 64-byte reports and so can't pass through the dongle.
- **Larger frames where the connection has them.** A high-speed USB keyboard (Hall effect and TMR boards usually are) can use bigger reports; the protocol is the same, only the frame size changes.
- **Extendable.** New subsystems and commands can be added without breaking older programs, and keyboards and users have ID ranges of their own.
- **Self-describing.** A configurator that has never seen this board can draw its layout, name its custom keycodes and edit its settings, including settings added after the configurator shipped.
- **Fast.** Range transfers fill reports. A negotiated window allows future pipelining.
- **Consent per operation.** Anything that can type, see what's typed, or replace the firmware needs the user to confirm that one operation on the keyboard.
- **Small.** The measured R87 Pro PQP build has about 42 KB of flash free and under 3 KB of RAM, so RAM is what the design protects.

## Non-goals

- **Bluetooth.** Raw HID doesn't work over Bluetooth on the R87 Pro today. PQP doesn't change that.
- **VIA compatibility on the wire.** PQP replaces VIA in PQMK firmware. Stock QMK firmware with VIA is the app's job to keep supporting.
- **Encryption or authentication of the computer.** Every program that can open the raw HID interface sees every reply. PQP is designed around that instead of pretending otherwise (see [Consent](#consent)).

## Transport

PQP uses the existing raw HID interface (usage page `0xFF60`, usage `0x61`). A frame is one HID report.

| Connection | Frame size | Notes |
|---|---|---|
| USB full speed | 32 bytes | today's `RAW_EPSIZE` |
| RK 2.4 GHz dongle (Linker module) | 32 bytes | the module forwards raw reports of exactly this size |
| Larger USB reports | 64 bytes or more | experimental client vectors only on these targets |
| Bluetooth | none | no raw HID |

- **The first byte of every frame is `0xF1`.** VIA uses `0x01`–`0x15` and `0xFF` there, Vial `0xFE`, SuperLumi `0xF5`, and the bootloader request `0x0B`, so a host can explicitly choose the right protocol. PQP builds exclude legacy handlers.
- **The frame size belongs to the connection, not the keyboard.** The same keyboard has 32-byte frames through its dongle and may have larger ones on its cable. The reply to `HELLO` says what the answering connection can carry.
- **Only the active connection is served.** Replies always go to the active host, so requests from any other connection are dropped, as SuperLumi and the bootloader request already do.
- **A message is one frame.** There is no fragmentation. Anything that doesn't fit a frame is a [blob](#blobs).

## Frames

Multi-byte values are little endian.

| Byte | Field | Meaning |
|---|---|---|
| 0 | magic | `0xF1` |
| 1 | kind | `0` request, `1` reply, `2` event |
| 2–3 | tag | chosen at random by the program for each request; the reply repeats it; `0` in events |
| 4 | subsystem | see [Subsystems](#subsystems) |
| 5 | command | within the subsystem; for an event, the event's ID |
| 6 | status | `0` in requests and events; the result in replies |
| 7 | length | payload bytes that follow |
| 8… | payload | 24 bytes in a 32-byte frame, 56 in a 64-byte frame |

Several programs can have the interface open at once and all of them see all replies. Choose a random tag distinct from every request the program still has outstanding. Tags help match replies, but two programs can still pick the same one.

### Status codes

| Value | Name | Meaning |
|---|---|---|
| `0x00` | `OK` | |
| `0x01` | `UNSUPPORTED` | unknown subsystem or command; this is what makes the protocol extendable |
| `0x02` | `BAD_REQUEST` | wrong length or a value out of range |
| `0x03` | `BUSY` | something else holds the resource (a waiting confirmation, the staging buffer) |
| `0x04` | `PENDING` | waiting for the user to confirm on the keyboard |
| `0x05` | `CANCELLED` | the user or a timeout refused it |
| `0x06` | `LOCKED` | this keyboard can't confirm, so it refuses the operation |
| `0x07` | `NO_STORAGE` | nowhere to save |
| `0x08` | `FAILED` | operation failed, optional subsystem detail |

### Pipelining

VIA waits for a reply after every report. PQP lets a program send several requests before reading replies:

- `HELLO` reports a **window**: how many requests may be outstanding on this connection.
- Replies come back in the order the requests were handled.
- Both shipping transports currently advertise one request. The USB driver can drain queued requests but that does not bound reply latency. The dongle can drop frames. Measure before increasing the window. Clients may repeat reads. Never automatically repeat a commit or a destructive operation after loss of a reply.

Commands take ranges where it makes sense (read N keycodes from position P), so one frame carries as many values as fit.

## Discovery

Core (subsystem `0x00`) is always present. Discovery proceeds in three steps.

1. **What can this connection carry?** Ask `HELLO` on every connection, including after switching between cable and dongle.
2. **What's built in?** Page through `SUBSYSTEMS`. A tool that only needs a standard capability, such as restarting in the bootloader, can stop here.
3. **What can I do with it?** Read the [keyboard description](#the-keyboard-description) for the exact commands, settings, blobs and events in this build. Read current values only when needed.

All three steps are open, read-only and safe to repeat. None starts a subscription, takes the staging buffer or requires a keyboard-specific probe.

### First contact

Send an empty `HELLO` (Core command `0x00`) in a report sized from the HID descriptor, with zero padding. Wait for one matching reply before pipelining. Check the magic, kind, tag, subsystem, command, status and length. Silence could also mean the connection is inactive. Don't infer a keyboard model or protocol from its USB IDs, especially through a receiver.

The `HELLO` reply always has the same 22-byte payload, even across major versions.

| Offset | Type | Field |
|---|---|---|
| 0, 1 | two u8 | protocol major, minor |
| 2 | u16 | report size in bytes, including the 8-byte PQP header |
| 4 | u8 | maximum outstanding requests, at least 1 |
| 5 | u8 | maximum data bytes in a `BLOB_READ` reply |
| 6 | u32 | staging capacity in bytes, zero for a build without uploads |
| 10 | 12 bytes | first 12 bytes of SHA-256 of the stored description, computed at build time |

Stop on an unknown protocol major, an inconsistent report size, a zero window or an invalid read size. The one-byte length limits a payload to `min(report size - 8, 255)` bytes. A read must carry at least one byte and fit this limit. A write chunk also has to leave room for its offset.

### Listing subsystems

`SUBSYSTEMS` (Core `0x01`) takes a `u16` cursor, initially zero. The reply starts with `next:u16, count:u8, entry_size:u8`, followed by exactly `count` entries. Each starts with `id:u8, major:u8, minor:u8, capabilities:u16`. Capability bits belong to that subsystem and major version. For example, Device bit 0 means the build supports `RESTART_BOOTLOADER`. It says nothing about whether the user will confirm it.

Entries are in increasing ID order. The cursor is an entry index, so even subsystem `0xFF` is usable. Return the index after the last entry or `0xFFFF` at the end. Out-of-range requests get `BAD_REQUEST`. The table is fixed for the life of the connection. Firmware can serve any page directly from flash.

With 32-byte reports, `4 + 4 × 5 = 24` payload bytes. A build with Core, Device, Keymap, Lighting, SuperLumi and one keyboard extension needs two requests.

| Cursor | Next | Count | IDs (hex) |
|---|---|---|---|
| 0 | 4 | 4 | `00 01 02 03` |
| 4 | `0xFFFF` | 2 | `04 80` |

Reject short entries, duplicate IDs, inconsistent lengths and non-advancing cursors. A lost page can be requested again with the same cursor. Never assume one full page means the list is complete.

### Reading the description

Core always serves blob `(0x00, 0x00)`. Its location, encoding rules and read commands are part of the protocol, so a new client can fetch the description without already having it.

1. Look up the `HELLO` digest in the local cache. Cache the verified description and its encoding and lengths together. On a hit, skip to step 4. Always use the current connection's limits and subsystem list.
2. On a miss, ask `BLOB_INFO` (Core `0x02`) with `subsystem:u8, blob:u8`. The reply starts with `stored_length:u32, decoded_length:u32, encoding:u8, access:u8`. Encoding 0 is plain bytes, 1 is gzip. Access bits 0 and 1 mean readable and writable respectively. The description is read-only and uses the digest from `HELLO`, so its reply ends here. Reject unknown encodings and excessive lengths before allocating memory.
3. Send `BLOB_READ` (Core `0x03`) with `subsystem:u8, blob:u8, offset:u32, count:u8`. Offsets refer to stored bytes. Request at most the advertised read size and the remaining length. An `OK` reply contains exactly those bytes. Match replies to offsets by tag. Zero counts and out-of-bounds ranges get `BAD_REQUEST`.
4. Verify the digest over the stored bytes. Limit decompression to the smaller of the advertised length and the client's size limit. Check the exact decoded length and schema. The set of subsystem IDs and their versions must match `SUBSYSTEMS`. The digest detects stale data and transfer errors. It doesn't authenticate the device.

Discard incomplete transfers on disconnect. If the digest or directory disagrees, restart discovery once with an empty cache. On persistent failure, report it and disable description-driven controls. A tool can still use independently recognised standard capabilities.

### Compatibility and extensions

- Protocol, description schema and each subsystem have independent major/minor versions. A minor release can add optional fields, commands, capability bits and trailing entry bytes. Skip unknown additions using `entry_size` or the enclosing field boundaries. Changing an existing meaning or requiring a new field takes a new major.
- Skip an unfamiliar subsystem major for native commands. An older client can still use settings expressed entirely in a supported Core settings format. An unknown description major disables all description-driven controls.
- Before interpreting or uploading a standard blob, check its owning subsystem's major version and the blob's `format` in the description. The transfer commands use Core even when the data belongs to another subsystem.
- Standard IDs have fixed meanings. In the [keyboard and user ranges](#subsystems), the number is only an address in this build. Each extension declares a stable, namespaced identifier such as `org.example.keyboard.side_bar`. Match native support by identifier and major, then use the current numeric address. Never dispatch a private command on the strength of `0x80` alone.
- Omitted features have no entries. Unknown commands return `UNSUPPORTED`. Temporary conditions such as an empty battery or a busy resource affect live state or command results, never the directory.

### Other Core commands

| Command | Reply |
|---|---|
| `ECHO` | the payload, unchanged; for measuring a connection |
| `SUBSCRIBE` | sets which events this connection gets (see [Events](#events)) |
| `CONFIRM_STATUS` | how a pending operation is doing (see [Consent](#consent)) |

## Blobs

A blob is a named piece of data addressed by a pair of bytes (subsystem, local ID). Reading and writing blobs is the only bulk mechanism, and it's SuperLumi's upload generalised.

| Command | Purpose |
|---|---|
| `BLOB_INFO id` | sizes, encoding and access as above, plus a checksum if the blob format specifies one |
| `BLOB_READ id, offset, count` | bytes from a stored blob, or from the staging buffer |
| `BLOB_BEGIN id, length` | start writing into the staging buffer |
| `BLOB_WRITE offset, bytes` | fill it; offsets make resends harmless |
| `BLOB_COMMIT checksum, token` | check it and hand it to its subsystem, which may ask for confirmation |

| Blob | Read | Write |
|---|---|---|
| 0/0 gzip description | yes | no |
| 0/1 staged bytes | yes | via staging commands |
| 2/0 map, encoders and layout | yes | confirmed |
| 2/1 VIA-format macro area | yes | confirmed |
| 2/2 concatenation of 2/0 and 2/1 | yes | confirmed |
| 4/0 running SuperLumi image | yes | confirmed |
| 8/0 dynamic rules on R87 Pro | yes | confirmed |

`BLOB_BEGIN` takes two ID bytes and a u16 length. Write a contiguous stream from zero, with a u16 byte offset and up to 22 bytes per 32-byte report. A wholly repeated matching chunk succeeds. Gaps, changed bytes and partial overlaps fail. `BLOB_BEGIN` returns `BUSY` during confirmation cooldown without reserving storage. Ten seconds of inactivity free an uncommitted buffer. Disconnect, suspend and loss of the visible confirmation indicator cancel staging. `BLOB_COMMIT` takes CRC-16/CCITT-FALSE (polynomial `0x1021`, initial `0xffff`, no reflection or final XOR) and a nonzero u32 confirmation token. Read 0/1 back in full after `PENDING` and before prompting.

Map words are little-endian u16 keycodes in layer, row, column order including holes. Encoder words follow in layer and encoder order, clockwise then counterclockwise. The final byte selects a zero-based layout, zero where fixed. Macros retain VIA's bytes and must end in zero. A combined restore updates all three under one confirmation. Lighting, saved scripts and volatile rules are outside this backup.

### Transaction storage

PQP borrows a contiguous byte range for one upload at a time. A second
`BLOB_BEGIN` gets `BUSY`. The client sees the same protocol on every
backend. Check each blob's write flag and maximum length. `HELLO` gives
the largest supported upload, which can exceed the script limit.

- Begin acquires the destination's range and clears it. Ordinary reads
  and typing continue to use the live data. Only blob 0/1 reads the staged
  bytes, including zeros for the unwritten tail.
- Commit checks completeness, CRC and the target's format before arming
  confirmation. A malformed chunk or rejected CRC leaves the transfer
  available for retry until it expires. Once pending, the bytes are frozen.
- The physical chord publishes the new data. Cancellation releases the range.
  The client checks the final status with its token.

On SuperLumi boards the script loader lends its existing RAM buffer to
map, macro, script and rule uploads. A script upload still needs a separate
save to persist. The ordinary EEPROM map backend retains the marker-based
recovery described below.

With wear leveling, PQP reports `NO_STORAGE` on a failed map commit, reset
or settings save. Both map reset and full reset stop before rewriting any
keycodes if the recovery marker cannot be invalidated. If a map or macro
upload fails during writing, PQP restores the previous live bytes from the
upload buffer without another flash write. The recovery marker may already
be invalid, so a cold boot can still restore defaults.

After a failed write the cache may contain unsaved lighting settings.
Live previews remain available. Lighting `SAVE` and `REVERT` return
`NO_STORAGE` until the driver successfully reloads or erases storage.
SuperLumi also uses this record to select the effect at boot. While the
error persists, `SCRIPT_SAVE` and `SCRIPT_ERASE` return `NO_STORAGE`
without changing the running or stored script.
Reconnect and verify the data before retrying.

For an EEPROM driver with a rollback snapshot, set `PQP_EEPROM_SHADOW = yes`
in the keymap's `rules.mk`. Enable RGB Matrix and define `CONFIRMATION_KEY`
and optionally `CONFIRMATION_WITH` as fixed row, column pairs with LEDs.
The shared confirmation engine also accepts the existing SuperLumi names.
Drivers with asynchronous LED publication can define `CONFIRMATION_ASYNC_FLUSH`.
Call `confirmation_queued()` only when accepting a frame. If it returns
true, call `confirmation_flushed()` from the foreground once every row
has been displayed, before accepting another frame. Rendering the next
frame may overlap publication.

Implement the optional range API in `drivers/eeprom/eeprom_driver.h`.
Begin must establish a durable baseline and return a writable RAM span.
Serve ordinary reads of that range from the baseline. Defer journal flushes
and preserve unrelated changes. Revoke the loan before a conflicting write.
Abort restores just the borrowed bytes. Commit must either publish the full
record durably or restore the old range and report failure. All calls run
in the foreground. The SH68F90 driver demonstrates this contract.

Map staging starts at the layout byte, immediately after the PQP marker.
After consent, moving the layout byte from the end of the map to its front
and shifting only the low bytes converts the wire words to EEPROM byte order
in place. The macro suffix stays put. Macro-only uploads borrow just that suffix.

At 24 data bytes per reply a 2,148-byte description takes 90 reads, the last for 12 bytes at offset 2,136. At one reply per millisecond that's 90 ms for the data alone. Actual time depends on the window and transport.

## Events

Events are frames the keyboard sends without being asked: battery level, layer state, a script runtime error and optional log lines. `SUBSCRIBE` takes a u16 mask. The first payload byte is a wrapping sequence number. The remaining bytes are layer bits (group 1, u32), runtime error (2, u8), battery percent (4, u8) or text (8, up to 23 bytes, only during visible observation). Use `diagnostics`, `script_info` or `power` after a gap.

- **Off by default.** A program turns on the groups it wants with `SUBSCRIBE`. Events use the report length of that subscription, including zero padding.
- Turning RGB off cancels uploads and stops visible observation. Layer, battery and script error events stay subscribed until expiry or session loss.
- **A subscription expires** after 10 seconds unless renewed. USB reset, reconfiguration, suspend and resume also end the subscription. A keyboard nobody is listening to sends nothing, which matters on battery and over the radio.
- **Events never wake the keyboard** and are dropped, not queued, while it sleeps or the connection is busy. Each event carries a counter so a program can tell it missed some and ask for the current state.
- State events carry the latest value. Lost diagnostic log text cannot be replayed.

## Consent

Every program on the computer that can open the interface is equally able to send requests and read replies, and a keyboard can type. So PQP sorts every command into one of three classes:

| Class | Examples | Rule |
|---|---|---|
| Open | discovery, description, lighting, battery, build info | answered straight away |
| Confirmed | keymap and macro writes, SuperLumi uploads, restart in the bootloader, settings reset, restore | the user confirms this one operation on the keyboard |
| Watching | key tester, matrix state, per-key analog readings | confirmed, and visibly active on the keyboard while it runs |

Append a random nonzero u32 token to each confirmed request, including a confirmed setting value. The device never echoes the token. `CONFIRM_STATUS` takes only the token. While pending it replies with one byte, 1 when ready for the chord after a visible blink, otherwise 0. Prompt only once, after 1.

After the chord, `WATCH` stays pending with readiness 0 until the steady
indicator reaches the LEDs. During this interval observation reads return
`LOCKED` and lighting changes return `BUSY`. If the indicator fails to appear
within two seconds, the request is cancelled. The first displayed steady
frame starts ten seconds of observation. `STOP` ends it early.

An empty initial `PENDING` payload means a 30-second timeout and a two-second cooldown. Firmware with custom timings returns two little-endian u32 values in milliseconds, timeout followed by cooldown. This applies only to the initial reply. The one-byte `CONFIRM_STATUS` readiness reply stays the same. Allow the full timeout for confirmation and wait for the cooldown after a successful operation before starting another. If polling ends without a final status, the outcome is unknown. Do not retry automatically.

1. The request returns `PENDING` and the confirm keys blink (Fn+CAL on the R87 Pro, fixed matrix positions that a keymap can't move).
2. The user releases both keys and presses them together after the blink. Any other key, a timeout, or a change of power state or connection cancels.
3. The program polls `CONFIRM_STATUS` with its token and gets `OK`, `CANCELLED` or the subsystem's error. After physical confirmation, turning lighting off leaves a deferred restart or host change intact. If the session ends before the first successful status poll, that handoff is cancelled and its token returns `CANCELLED`.

What makes this safe when other programs are watching:

- **Confirmation covers one operation.** While something waits, everything that could change it returns `BUSY`, and `BLOB_READ` shows exactly what the keys would start. A program checks that before asking the user to press.
- **One thing waits at a time**, and a cancel that wasn't the user's key press keeps its place until its time runs out, so another program can't swap its own request in under the blink.
- **A keyboard with no way to confirm refuses** (`LOCKED`). PQP rejects `SUPERLUMI_INSECURE`. The RGB chord detector works independently of SuperLumi. A Core build without an upload provider omits confirmed commands and advertises zero staging capacity.

Unlike Vial and XAP, there is no unlock that opens everything until the keyboard restarts.

## Subsystems

| ID | Subsystem | Replaces | Contents |
|---|---|---|---|
| `0x00` | Core | | discovery, generic settings, blobs, events, confirmation |
| `0x01` | Device | VIA, bootloader request | identity, build string, uptime, restart, optional bootloader restart, settings reset |
| `0x02` | Keymap | VIA | layers, keycodes and encoders in ranges, macros, layout options |
| `0x03` | Lighting | VIA | RGB matrix and side light settings, enabled effects; try, then save |
| `0x04` | SuperLumi | `0xF5` commands | run, save, erase, info; script parameters; runtime errors as events; LED readback; values from the computer |
| `0x05` | Connection and power | | active host, Bluetooth slots, pairing, battery and charging, sleep timeouts, last wake reason |
| `0x06` | Diagnostics | debug console | key tester, scan rate, log stream, per-key bounce counters |
| `0x07` | Behaviour settings | Vial | tapping term and other settings that are compile-time today |
| `0x08` | Dynamic features | Vial | tap dance, combos, key overrides |
| `0x09` | Analog keys | | actuation points, rapid trigger, calibration (Hall effect and TMR boards) |
| `0x80`–`0xBF` | Keyboard | `raw_hid_receive_kb` | a keyboard's own commands |
| `0xC0`–`0xFF` | User | `raw_hid_receive` | a keymap's own commands |

Persistent settings follow SuperLumi's rule. Changes apply in memory first. An explicit save lets a program preview changes without wearing storage and revert them before saving.

## The keyboard description

The description is a UTF-8 JSON object, optionally gzip-compressed. The build combines the resolved keyboard and keymap metadata, enabled features and subsystem definitions. Firmware serves the resulting bytes from flash. It never has to parse JSON or keep a second copy in RAM.

The description gives the configurator the information it would otherwise need from a VIA definition and a list of supported commands. The keyboard also hosts the **live keymap**. Read that separately through Keymap, so remapping a key or switching layers leaves the description cache valid.

### What the keyboard supplies

| Field | Contents |
|---|---|
| `schema` | `[major, minor]`, initially `[1, 0]` |
| `keyboard` | stable keyboard path including revision where applicable, manufacturer, display name and keymap name. Include the bootloader family if known, for example `wb32-dfu` |
| `matrix`, `layouts` | rows and columns, named layouts with key positions, dimensions and rotations in QMK layout coordinates, and a zero-based matrix position for each key. Layout options map stored values to the keys shown for each variant |
| `encoders`, `leds` | encoder count and indexed LED array, with coordinates, flags and optional matrix association. `encoder_positions` supplies optional knob geometry. An underglow LED needn't have a matrix position |
| `confirm` | fixed matrix positions, empty if unavailable. `confirm_legends` gives corresponding printed legends. Remapping a key doesn't move the chord |
| `keymap` | layer count, keycode spec version, custom keycodes with numeric value, symbol and label, macro count and byte capacity |
| `subsystems` | one entry per advertised subsystem, including Core, with its numeric ID, stable name, version and inventories below |

Omit inapplicable optional sections. For the R87 Pro, the app can draw the 6 × 17 matrix as a physical layout, label `0x7E02` as `SL_NEXT` (“Next side light preset”) and highlight `[5, 9]` and `[0, 13]` for confirmation. A keycode the app can't decode stays visible as its raw number and survives an unrelated edit.

### What each subsystem supplies

Each subsystem has an `id`, a `name` (the namespaced identifier for extensions) and a `version` pair. Each inventory is an array. An absent array is empty. IDs are local to the subsystem and inventory, so command 1, event 1 and blob 1 can coexist. Include only what's compiled in, even when two builds share the same USB IDs.

| Inventory | Each entry describes |
|---|---|
| `commands` | byte ID, stable name, consent class and little-endian request/reply formats. `B`, `H` and `I` are u8, u16 and u32. `12s` holds 12 bytes and `*` means trailing data |
| `events` | byte ID, name, subscription group, consent class, payload format and the command or setting to read after a missed update, if available |
| `blobs` | byte ID, name, content format and version, read/write support, maximum size and consent per operation. Ask `BLOB_INFO` for current size and checksum |
| `settings` | values the generic editor can read or change, with their types, limits, labels and access rules |
| `groups` | ordered, labelled groups of setting IDs for the editor. Ungrouped settings appear under the subsystem name |

For example, Device can list `RESTART_BOOTLOADER` as a confirmed command taking only the token. A client that understands it can offer a restart and explain which bootloader to expect. A client that doesn't can show the capability in diagnostics. Discovery alone never triggers an action. Complex features such as compiling a SuperLumi script still need dedicated client code.

### Generic settings

Use the same Core commands for a standard brightness setting and for a keyboard-specific setting added years later. A setting has a stable `id` (u16), machine-readable `name`, plain-text `label`, `type`, `access` and `consent`. Optional fields include `help`, `unit`, `default` and `visible_if`. Defaults describe factory values. Always read the current value from the keyboard.

| Type | Wire value | Editor |
|---|---|---|
| `bool` | u8, 0 or 1 | switch |
| `u8`, `u16`, `i16`, `u32` | integer of the given width | number or slider with inclusive `min`, `max` and positive `step` relative to `min` |
| `enum` | u16 | choice of explicit `[value, label]` pairs. Values can have gaps |
| `hsv` | three u8 values, hue, saturation, value. Optional `max_value` caps the third byte only and defaults to 255 | colour picker |

All four commands use Core in the frame header. Their payload starts with `subsystem:u8, setting:u16`. Values use the declared type and the usual little-endian encoding. An immediate `OK` reply returns the resulting live value. After `PENDING`, poll `CONFIRM_STATUS` and reread the value on success.

| Core command | Additional request bytes | Effect |
|---|---|---|
| `0x04 GET` | none | read the live value |
| `0x05 SET` | value | apply in RAM after validation and any required confirmation |
| `0x06 SAVE` | expected value | persist just this setting if its live value still matches, otherwise return `BUSY` and let the client reread |
| `0x07 REVERT` | none | restore the saved value, or the factory default if never saved |

`access` is `read` (GET), `volatile` (GET and SET) or `persistent` (all four). A volatile control has no Save button. The generic editor is for ordinary readable values. Watching data uses the dedicated [consent](#consent) flow. For changes, `consent` is `open` or `confirmed` and applies to SET, SAVE and REVERT, including previews. A confirmed change needs an explicit user action in the app before sending it. Don't send one for every slider movement.

The firmware resolves the target and enforces access, type, range, step, allowed choices, dependencies and consent on every request. An unknown setting or unsupported operation returns `UNSUPPORTED`, a malformed or disallowed value returns `BAD_REQUEST`. Freeze the exact target and value while confirmation is pending. A client can't lower the consent class by using Core instead of a native command.

Some drivers store several settings in one record. For example, RGBLight saves brightness, effect and colour together. To save brightness alone, update that field in the previously saved record. Copying the whole live record would also persist someone else's preview. Keep coupled changes that must succeed together in their own subsystem operation.

If a saved RGB Matrix effect is absent from the current build, GET and
REVERT report the same fallback effect the keyboard renders. The original
ID survives a preview and revert, so switching back to a build with that
effect restores it. SET still requires an effect listed by the current build.

**Physical lighting shortcuts can save a preview.** QMK saves the entire
lighting record when a shortcut writes it. If you preview red and then
adjust brightness on the keyboard, Revert can restore red. The order can
also be reversed. RGB Matrix can defer the brightness write until the
next frame and include a preview started in the meantime. Let the
shortcut take effect before starting a preview, and finish or revert
the preview before using another shortcut.

### The R87 Pro side light

RGBLight selects animation speed through effect variants. The side bar omits setting 7 and keeps colour at 8. Matrix speed remains setting 3.

This excerpt shows how Lighting (ID 3) could describe two controls. The effect list is shortened here. The build emits every enabled choice with its actual firmware value.

```json
{
  "id": 3,
  "name": "lighting",
  "version": [1, 0],
  "groups": [
    { "label": "Side light bar", "settings": [5, 6] }
  ],
  "settings": [
    {
      "id": 5, "name": "side_effect", "label": "Effect", "type": "enum",
      "choices": [[0, "Off"], [1, "Static"], [2, "Breathing 1"]],
      "access": "persistent", "consent": "open"
    },
    {
      "id": 6, "name": "side_brightness", "label": "Brightness", "type": "u8",
      "min": 0, "max": 255, "step": 1,
      "visible_if": { "setting": 5, "op": "ne", "value": 0 },
      "access": "persistent", "consent": "open"
    }
  ]
}
```

The app reads the effect with GET payload `03 05 00`. If the reply is `01 00` (Static), it shows the slider and reads brightness with `03 06 00`. Dragging to 80 sends SET with `03 06 00 50`. Save sends the same payload with command `0x06`. Revert sends `03 06 00` with command `0x07`. No R87-specific code runs in the app.

`visible_if` compares another setting in the same subsystem to a typed literal using `eq`, `ne` or `in` (a list). Evaluate it against live values and refresh dependent controls after a change. Visibility only affects presentation. The firmware independently decides whether a change is valid.

### Handling unfamiliar descriptions

Treat all labels and help as plain text. Never execute expressions, load remote resources or take command bytes from a menu. The generic editor only issues the four Core operations above. Skip unfamiliar control types, unresolved conditions and unknown access or consent rules. Preserve unknown enum values until the user chooses a replacement. A missing group or unsupported feature shouldn't prevent editing unrelated settings.

### Fixed keymaps

A board with a fixed matrix and no upload provider may set `PQP_STATIC_LAYERS`
to its compiled layer count in the PQP keymap’s `rules.mk`. Verify this
count against `ARRAY_SIZE(keymaps)` in the keymap. The keymap and backup
blobs then contain the same read-only little-endian keycodes followed by
a zero layout byte. The description reports zero text macro slots and
omits the macros blob. Local dynamic macro recording remains independent.
This profile needs no dynamic keymap EEPROM allocation.

## One definition, generated code

`data/pqp/protocol.hjson` is the wire registry. `pqmk generate-pqp --clients` updates the checked-in Python and TypeScript command formats and statuses. `pqmk generate-pqp --check` fails on stale output. The transport adapters, typed operations and device handlers are maintained alongside the registry. Run `node tests/pqp/client.mjs` with a Node version supporting TypeScript type stripping. Python and TypeScript share `tests/pqp/vectors.json`.

For a firmware build, Make compiles `quantum/pqp/metadata.c` with the target flags and extracts sections with objcopy. This resolves limits, enabled effects, geometry and feature flags without executing the target. The Python generator combines these with resolved keyboard information and optional `keymaps/<keymap>/pqp.json`. Inspect `.build/obj_<target>/src/pqp_meta.json` to see the decoded description. The generated header contains the compressed bytes, digest, directory, request sizes, storage identifier, setting bounds and extension callbacks. The dispatcher checks the generated request table before entering the C handlers.

To add a keyboard switch, see `keyboards/royal_kludge/r87pro_tri_mode/keymaps/default/pqp.json`. Declare a namespaced extension and an open volatile boolean setting. Implement `bool pqp_switch_128_1(bool set, bool value)` for subsystem 128, setting 1. Return the live value in both cases. Missing callbacks fail at link time. Other extension types need a generator and firmware handler. Duplicate addresses, names, invalid switch defaults, missing group references and cyclic visibility rules fail generation.

## Build options and migration

Set `PQMK_HOME` to this checkout before invoking the launcher. Use `default` for PQP and SuperLumi on `royal_kludge/r87pro_tri_mode`, `ducky/one3/sf` and `ducky/one3/full`. Use `static` for a fixed keymap. The Ducky static builds omit SuperLumi. The TypeScript client in `data/pqp/client.ts` expects a report exchange function.

```sh
export PQMK_HOME="$PWD"
pqmk lint -kb ducky/one3/sf -km default
pqmk compile -kb ducky/one3/sf -km default
```

`PQP_ENABLE = yes` enables raw HID and dynamic keymaps and excludes VIA and legacy raw bootloader commands. The R87 Pro and One 3 default keymaps enable SuperLumi. The RK87 Tri-Mode and Sink87G RGB use the EEPROM shadow provider without SuperLumi. Add `-e PQP_BOOTLOADER_ENABLE=yes` only for builds that should offer a physically confirmed bootloader restart. Check Device capability bit 0. `pqmk bootloader` and `pqmk superlumi-upload` default to PQP. For older devices explicitly pass `--legacy`. Neither command retries through the legacy protocol automatically.

### Preserving a keymap

**Before upgrading**, select the correct VIA device and source keyboard. A VIA device cannot identify its keyboard path or geometry. Keep exports private because macros can contain sensitive text. Use `--path` or `--device VID:PID` when needed.

```sh
umask 077
pqmk pqp via-export -kb ducky/one3/sf > via-backup.json
```

Check the file and keep a copy. Changing formats in either direction can reset the dynamic area. After installing the matching PQP firmware, verify the identity before restoring.

```sh
pqmk pqp discover
pqmk pqp describe
pqmk pqp restore --file via-backup.json
pqmk pqp backup > pqp-backup.json
```

To edit several keys at once, edit a copy of the JSON backup and restore it once. `keys` and `knobs` are arrays of numeric keycodes and `macros` is hexadecimal. The client checks board path, geometry, layers, slot count, keycodes and capacity. It verifies staging before prompting and reads back the result. Preserve unrecognised keycodes. Restore checks geometry but cannot tell whether two firmware builds give the same meaning to every custom keycode.

PQP keeps the existing four-byte header area. A format byte (`0xD1`) and two bytes derived from the storage geometry precede the layout byte. A mismatched or invalid marker resets the dynamic map, layout and macros at boot. RAM-staged map commits invalidate the marker before writing and verify bytes before marking the record valid. An interrupted marker-based write can therefore lose the previous map. The shadow backend retains the previous snapshot until publication succeeds. Keep a backup. Script storage and board-owned data use their original backends. `reset_map` restores map and layout only. `reset` also calls the firmware's eeconfig initialiser and resets macros. It releases held reports, reloads the keymap flags and clears active layers immediately. On the R87 Pro it also restores the default Bluetooth profile and discards any unfinished per-key lighting edit.

### Operating the supplied profiles

- `pqmk pqp get --setting brightness` reads Lighting, the default subsystem. Preview with `set --setting brightness --value 80`, then `save --setting brightness --value 80` or `revert --setting brightness`. Brightness and HSV value refer to the same byte. Use `--subsystem 128 --setting show_battery` for the R87 Pro example.
- `pqmk superlumi-upload --save example.slumi` confirms running and saving separately. Saving or erasing a script leaves unsaved brightness, colour and speed previews in RAM. `script_info` reports limits, LED count, rows, columns, loaded state, runtime error, storage, active effect, bytecode version and confirmation mode. `host_values` takes four bytes. `led_read` takes a start index and count and returns the VM's RGB buffer during observation.
- `pqmk pqp diagnostics` returns scans per second and the low 16 layer bits. `watch` requires the chord. While its indicator is lit, `matrix` returns little-endian row masks and `bounce --value '[0]'` on the R87 Pro returns saturating counts of raw transitions within the debounce interval for row zero. `subscribe --value 7` listens for the three state groups. The optional fourth group uses the `pqp_log` hook.
- R87 Pro `tapping_term` (7/1) is volatile and requires confirmation. `rules` reads the volatile rule set. `set_rules --file rules.json` replaces it under one confirmation. Replacing rules preserves the current combo and key override toggles. If a tap dance is active at confirmation, the keyboard returns `BUSY` and keeps the previous rules. Retry the upload after the dance finishes. Each of `tap_dances`, `combos` and `overrides` holds at most four triples of u16 values. They mean single/double/zero, first/second/result and trigger/modifier mask/replacement respectively. Use nonzero keycodes, distinct combo inputs and a modifier mask from 1 to 255. The wire order is as listed, each group containing a count byte and four triples with unused slots padded to zero. Bind a dance using the corresponding QMK tap dance slot. An override trigger must be a supported non-modifier key. Put modifiers in the mask. Tap outputs and override replacements require a supported basic key, optionally modified (through `0x1FFF`). A combo can also invoke a full QMK action, including a macro.

Tap dances use QMK's ordinary key registration. Two keys that both
produce Left Shift share one modifier bit. Releasing either can release
Shift on the host while the other key is still held. This also applies
to a tap dance that emits Left Shift. Use opposite sides if you need
two independent Shift keys.

Dynamic rule capabilities (subsystem 8) describe the supported basic keys. Keyboard keys (`0x04–0xA4`) and modifiers (`0xE0–0xE7`) are always available. Bit 0 adds system and consumer keys (`0xA5–0xC2`). Bit 1 adds mouse keys (`0xCD–0xDF`). The R87 Pro PQP build sets only bit 0.
- `quantum/pqp/analog.h` defines a provider interface. `analog_info` returns position count and maximum travel in micrometres. `analog_config` takes a row-major index, actuation distance and rapid trigger distance, with zero disabling rapid trigger. Configuration and calibration require confirmation. Reading samples requires observation. Only `-e PQP_TEST_ANALOG=yes` supplies a synthetic provider in these builds.

### Connection and power (0x05)

The R87 Pro and the writable RK87 Tri-Mode and Sink87G RGB builds share the same six-byte
`power` reply. A client can request it with `pqmk pqp power`. Check
the subsystem directory first. The transport used for the query can
differ from the host being selected.

| Byte | Field | Values |
|---|---|---|
| 0 | Host | USB 2, Bluetooth 3, 2.4 GHz 4 |
| 1 | Selected Bluetooth slot | Zero-based, retained while another host is active |
| 2 | Last battery sample | 0–100 percent, 255 unknown |
| 3 | Power level | Active 0, Sleep 1, Stop 2, Off 3 |
| 4 | Charge state | Disconnected 0, charging 1, full 2, unknown 255 |
| 5 | Last wake reason | None 0, matrix 1, pin 2, host 3, explicit wake request 4 |

Battery events (group 4) use the same encoding as byte 2. On both RK87 models,
the radio supplies the gauge only while wireless is active. USB returns
the last sampled value since boot, which can be stale. Show 255 as
unavailable. The Sink87G has no charger reading. The Tri-Mode has a separate charge completion pin.

`sleep_ms` (5/1) changes the idle Sleep timeout in RAM. The range starts
at 1,000 ms and ends at the earlier of 600,000 ms and the board's enabled
Stop timeout (300,000 ms on the R87 Pro). Boards with Stop disabled allow
the full range. Boards with a Stop timeout below 1,000 ms omit this setting.
Staging, pending confirmation and active observation defer idle sleep
without resetting the idle timer. After a successful upload, the keyboard
also stays awake through the confirmation cooldown and up to ten seconds
of readback, so a client can verify the upload and request a save.
Polling cannot extend that interval. Host suspend and explicit power
requests still cancel the transaction. Reboot restores the board default.

`select_host` takes `[host, profile, pair]`. Use a valid zero-based
Bluetooth slot or zero for other hosts. Pairing (1) can replace an
existing bond and is refused for USB. Use 0 for an ordinary switch.
The keyboard checks the selection at request time, on physical
confirmation and again just before switching. The client must poll the
matching token within two seconds after confirmation. The firmware
allows the reply to leave before changing drivers. Reconnect and
rediscover afterwards.

The R87 Pro selector can veto a change. The RK87 Tri-Mode and Sink87G
accept a temporary override until the next switch edge or restart.
The saved wireless preference stays intact. Only USB carries PQP on
these boards, so return with Fn + T before sending more requests.

To add a board, set `PQP_POWER_ENABLE = yes` and `LOW_POWER_ENABLE = yes`
in the PQP keymap with physical confirmation enabled. Implement the two
host hooks from `quantum/pqp/power.h`. The first checks board policy
without side effects. The second runs after the driver switch and
should pair only when requested. Override `pqp_charge_state` for charger
telemetry and `pqp_battery_percent` for a custom gauge. Defaults are the
core battery reading when enabled and unknown for unavailable fields.
The core reports unknown to PQP until the first valid sample, even if a
legacy caller sees 100%. It keeps the last valid sample across missed
replies, so the percentage can be stale while the radio is idle.

### Measurements

These are bytes from the linked ARM images. The measurements use a development build with a 12-byte `QMK_VERSION`. The embedded revision string can shift the flash figures by a few bytes. Flash headroom is `__flash0_end__ - __flash0_free__`. Heap space is `__heap_end__ - __heap_base__` after static allocation. It does not measure stack high-water marks or the peak cost of a write. These measurements predate the profile renames. The R87 Pro’s five-layer VIA build used the fixed keymap (now `static`), and its PQP build used what is now `default`. The One 3 boards used the former `superlumi` (VIA) and `pqp` (now `default`) profiles. All PQP builds had software bootloader entry off.

| Board | Layers | Macro bytes | Flash free, legacy → PQP | Heap, legacy → PQP | Description JSON → gzip | 24-byte reads |
|---|---:|---:|---:|---:|---:|---:|
| R87 Pro | 5 | 351 | 56812 → 41800 | 3816 → 2856 | 15959 → 3232 | 135 |
| One 3 SF | 6 | 595 | 9980 → 4060 | 896 → 824 | 18056 → 2777 | 116 |
| One 3 Full | 4 | 215 | 11456 → 5484 | 312 → 240 | 15336 → 3064 | 128 |

The last column counts data requests alone. At a hypothetical one reply per millisecond those numbers also give milliseconds. No radio or USB throughput measurement is implied.

## Implementation log

Record changes here with the date, evidence, resulting behaviour, compatibility impact and regression check. Keep registry, handlers, generated bindings and tests together when changing a wire format.

| Date | Limitation or observation | Decision and compatibility impact | Check |
|---|---|---|---|
| 2026-12-19 | The complete descriptions are 15–18 KB plain and 2.7–3.3 KB compressed. The SF has under 1 KB left after linking. | Serve gzip from flash, bound host decoding to 1 MiB and limit extended diagnostics and rules to R87 Pro. Clients use the directory. | Compare generated JSON with the linked ELFs and run discovery on all three. |
| 2026-12-19 | USB uses a 32-byte endpoint and the Linker queue can drop reports. Real concurrent throughput is unknown. | Both advertise window 1 and 24-byte reads. Larger frames are supported in client tests and a 64-byte dispatcher simulation. Real hardware remains at 32. | Shared 32/64/512-byte client vectors, Linker callback test including busy queue and expiry. |
| 2026-12-19 | A second complete map and a staging bitmap compete with existing macro storage and working RAM. All three combined backups fit the existing 2048-byte upload buffer. | Ordered writes with identical retries and one frozen batch per chord. An interrupted persistent commit recovers defaults. VIA migration requires prior host export. | One 3 migration, suspend and reconfiguration, conflicting writes, cancellation, readback and cold boot. |
| 2026-12-19 | Only the RGB confirmation engine supplies visible consent. A host change or reset can remove the return path. | Reuse that engine, reject insecure builds, require a separate bootloader opt-in and defer handoff until status acknowledgement. There is no session unlock. | Default and boot-enabled One 3 tests, inactive Linker rejection. |
| 2026-12-19 | Full VIA capacity leaves no reserved rule region, and none of these boards has analog switches. | Keep four volatile slots per rule kind and volatile behaviour settings on the R87 Pro. Analog requires an explicit provider. Older tools can ignore both subsystems. | Upload and inspect native slot counts in the R87 Pro ELF. Test the synthetic driver on both Full capacities. |
| 2026-12-19 | Changing a Make feature override reused a stale directory during an incremental bootloader build. | Re-evaluate metadata on every build and preserve the generated header timestamp only for identical bytes. No wire change. | Switch flags in one object directory and assert the expected profile before simulation. |
| 2026-12-19 | Valid colour previews returned `OK` with a new HSV value while the matrix was off, or while an RGBLight effect retained a channel. A subsequent `GET` returned the old value. | Store the preview in RAM even when a channel is currently unused. Keep the effect and saved record unchanged. No wire change. | Seed 1, step 310 on `sf-128` and step 100 on `side`. Compare each lighting operation with all four live values. |
| 2026-12-23 | A separate 976-byte restore exceeds the Sink87G XRAM budget. | Borrow the EEPROM shadow and share RGB confirmation across providers. PQP 1.0 frames are unchanged. | Test rollback, interrupted publication, map and macro edits, combined restore and cold boot. |
| 2026-12-24 | The One 3 SF synthetic analog build exceeded its flash budget by 128 bytes after adding display acknowledgement. | Encode PDMA data with a 128-byte nibble table. Both One 3 models retain the same flash partitions and waveform. | Compare all 256 channel values on both layouts and simulate a delayed frame and a PDMA abort. Check interrupt timing on hardware. |
| 2026-12-24 | A battery driver can start without a reading, a tap dance can outlive a rule change and read-only builds can subscribe without confirmation. | Report unknown until the first valid sample, refuse rule changes during active dances and end subscriptions on USB session changes. | Run battery unit tests, Linker power and tap-dance tests, and One 3 core reset and suspend tests. |
| 2026-12-26 | The R87 Pro now uses PQP by default. | Build `default` for PQP and `static` for the fixed keymap. Export VIA mappings before upgrading. | Confirmed PQP on hardware over USB and the stock 2.4 GHz dongle. Radio contention during sustained typing remains unmeasured. |
| 2026-12-26 | Both One 3 models now use PQP and SuperLumi by default. | Use `static` for the fixed build. VIA remains a migration test fixture. | The SF retained six layers, the ANSI layout, macros and the 614-byte Chomper script across a VIA upgrade. Combined NKRO and script playback passed on hardware. Full-size remains emulator-only. |

## Reproducing the checks

For the optional long confirmation test, build the R87 Pro `default` keymap with `EXTRAFLAGS="-DSUPERLUMI_CONFIRM_TIMEOUT=60000 -DSUPERLUMI_CONFIRM_COOLDOWN=3750"`. Run `uv run tests/pqp/linker.py --timing path/to/build.elf` to simulate a user confirming after 40 seconds and check both sides of the cooldown boundary. Use the default build for the other Linker tests.

Run `pytest -q lib/python/qmk/tests/test_pqp.py` with `PYTHONPATH=$PWD/lib/python` and `ORIG_CWD=$PWD`. Run `uv run tests/pqp/linker.py` after building the R87 Pro. The test uses the real ELF with stub transports, timer and LED output. `uv run tests/pqp/one3.py` needs the optional sibling lab simulator. Build both default ELFs and a VIA migration fixture for each model. The fixture uses a separate output name to preserve the fixed build.

```sh
for model in sf full; do
    pqmk compile -kb "ducky/one3/$model" -km default
    pqmk compile -kb "ducky/one3/$model" -km static -t elf \
        -e VIA_ENABLE=yes -e SUPERLUMI_ENABLE=yes -e TARGET="ducky_one3_${model}_via_test"
done
uv run tests/pqp/one3.py
```

The test covers both 128 and 256 KiB variants. Pass `sf` or `full` to select a model. Set `PQP_PROFILE=boot`, `analog` or `core` to test builds with bootloader enabled, the synthetic analog provider or SuperLumi disabled. For the SF fixed-map test, build with `-e SUPERLUMI_ENABLE=no -e PQP_STATIC_LAYERS=6` and run `PQP_PROFILE=static uv run tests/pqp/one3.py sf`. The default profile expects none of those overrides.

To test PQP without lighting, build both One 3 models with
`-e SUPERLUMI_ENABLE=no -e RGB_MATRIX_ENABLE=no` and run
`PQP_PROFILE=dark uv run tests/pqp/one3.py`. The directory and description
must both omit the lighting subsystem.

To verify the RGB effect IDs with a community module, use the bundled Flow
effect on the R87 Pro. This build replaces the default PQP test ELF.

```sh
pqmk compile -kb royal_kludge/r87pro_tri_mode -km default -e KEYMAP_JSON=tests/pqp/flow.json
uv run tests/pqp/linker.py --flow .build/royal_kludge_r87pro_tri_mode_default.elf
```

### Randomized conformance

`tests/pqp/conformance.py` selects valid operations and values using a seed. It runs the Python client against built ELFs in simulation. The runner checks report framing, directory slices, description ranges, rule installation, matching retransmissions and live versus saved lighting. `--typescript` replays each request and response through the TypeScript client with fresh tags. Temporary report pairs are discarded after each run. Counts refer to firmware exchanges, so a replay does not double the total.

```sh
uv run tests/pqp/conformance.py --boards linker usb wide --seed 65 --seeds 64 --steps 2000 --jobs 8 --typescript
uv run tests/pqp/conformance.py --boards side --seeds 32 --steps 2000 --jobs 6 --typescript
uv run tests/pqp/conformance.py --boards sf-128 sf-256 full-128 full-256 --seeds 4 --steps 1000 --jobs 4 --typescript
uv run tests/pqp/conformance.py --boards sf-128 sf-256 full-128 full-256 --seeds 2 --steps 100 --jobs 4 --typescript --persist
```

`wide` uses a synthetic 64-byte USB endpoint. `side` exercises native R87 Pro RGBLight mode changes with a RAM settings record and stub LED output. The One 3 profiles require the sibling lab simulator. `--persist` adds a confirmed keymap and text macro batch, then checks the map, macros and saved lighting after a simulated cold boot.

To replay a failure, select its board and seed and set `--steps` to the zero-based failing step plus one. For a persistence or TypeScript failure keep the original step count and flags.

Outstanding hardware checks include peak stack, scan latency during persistence, radio contention under sustained typing, bare USB resume without reconfiguration and real analog sensing. Split transport remains unspecified.
