"""Talking to a keyboard's SuperLumi support over raw HID (see quantum/superlumi/superlumi.c).
"""
import secrets
import struct
import time

from qmk.superlumi import bytecode

RAW_HID_ID = 0xF5
VIA_UNHANDLED = 0xFF  # VIA's reply to a command it doesn't know: the packet back, with this first
PACKET_SIZE = 32
PROTOCOL_VERSION = 7

# The raw HID interface QMK uses for VIA and raw_hid_receive()
USAGE_PAGE = 0xFF60
USAGE = 0x61

CMD_INFO, CMD_BEGIN, CMD_DATA, CMD_COMMIT, CMD_SAVE, CMD_ERASE, CMD_CONFIRM, CMD_READ = range(8)

# How the keyboard confirms uploads (INFO byte 16)
CONFIRM_NONE, CONFIRM_KEY, CONFIRM_LOCKED, CONFIRM_KEYS = range(4)

STATUS = {
    0x80: 'unknown command',
    0x81: 'bad length',
    0x82: 'bad offset',
    0x83: 'no script',
    0x84: 'this keyboard cannot save scripts',
    0x85: 'storage error',
    0x86: 'the lighting is off; turn it on first',
    0x87: 'waiting for the confirm key',
    0x88: 'cancelled on the keyboard (another key was pressed, the time ran out, the lighting went off, or the keyboard slept or changed connection)',
    0x89: 'this keyboard takes no uploads: it has no confirm key (SUPERLUMI_CONFIRM_KEY), or one of its confirm keys has no LED',
    0x8A: 'another upload is waiting for confirmation on the keyboard: do not press the blinking key for it (it gives up after 30 seconds)',
    0x8B: 'the keyboard is still finishing the last upload (after a cancel that was not a key press, for up to 30 seconds), or has just started',
}
STATUS_BAD_LENGTH = 0x81
STATUS_NO_SCRIPT = 0x83
STATUS_NO_STORAGE = 0x84
STATUS_PENDING = 0x87
STATUS_BUSY = 0x8A
STATUS_COOLDOWN = 0x8B
CONFIRM_POLL = 0.1  # seconds between asking whether the upload was confirmed
COMMIT_RETRY = 10  # seconds to retry COMMIT while the keyboard pauses after the last upload (2 s)
# Request bytes after the status that replies keep, so a reply to another program's request (whose replies every
# program reading the keyboard sees) can be told apart: the length, the offset and count, and the tag
ECHOED = {CMD_BEGIN: 2, CMD_DATA: 3, CMD_COMMIT: 4, CMD_CONFIRM: 4, CMD_READ: 3}
# Why the VM rejects a script, where its error name alone doesn't say
REJECTIONS = {
    'magic': 'not a script for this firmware (made for another bytecode version?)',
    'limits': "too many variables, or its arrays don't fit the keyboard's memory",
}
for _index, _name in enumerate(bytecode.ERRORS):
    if _index:
        STATUS[_index] = f'script rejected: {REJECTIONS.get(_name, _name)}'

CHUNK = PACKET_SIZE - 6  # image bytes per DATA or READ packet
DO_NOT_PRESS = 'another program changed the upload on its way to the keyboard: do not press the blinking key (it gives up after 30 seconds)'
DO_NOT_PRESS_BLINKING = 'if keys blink on the keyboard, do not press them (they give up after 30 seconds)'


class SuperLumiError(Exception):
    def __init__(self, message, status=None, reply=None):
        super().__init__(message)
        self.status = status  # the keyboard's status code, for errors it reported
        self.reply = reply


class NotSuperLumiError(SuperLumiError):
    """The device doesn't answer SuperLumi commands."""


class Keyboard:
    """A keyboard with SuperLumi, reached through a transport with exchange(packet) -> reply and idle(seconds)."""
    def __init__(self, transport):
        self.transport = transport
        self.identified = False  # it answered a SuperLumi command
        self.keys_count = False  # the last pending() found the blink shown long enough for the keys to count

    def command(self, command, payload=b''):
        # Byte 2 is the status in replies; requests leave it empty
        packet = bytes([RAW_HID_ID, command, 0]) + bytes(payload)
        packet = packet.ljust(PACKET_SIZE, b'\0')

        def other(reply):
            # A late reply to an earlier SuperLumi request, or a reply to another program such as VIA. Until the keyboard
            # is known to have SuperLumi, VIA's "unhandled" echo of this request answers it: no SuperLumi
            if len(reply) < 2:
                return False
            if reply[0] == RAW_HID_ID:
                echoed = ECHOED.get(command, 0)
                return reply[1] != command or reply[3:3 + echoed] != packet[3:3 + echoed]
            return self.identified or not (reply[0] == VIA_UNHANDLED and reply[1] == command)

        reply = self.transport.exchange(packet, skip=other)
        if len(reply) < 3 or reply[0] != RAW_HID_ID or reply[1] != command:
            if self.identified:
                raise SuperLumiError('unexpected reply from the keyboard; is another program using it?')
            raise NotSuperLumiError('the keyboard does not support SuperLumi')
        self.identified = True
        if reply[2] != 0:
            raise SuperLumiError(STATUS.get(reply[2], f'error {reply[2]}'), reply[2], reply)
        return reply

    def info(self):
        r = self.command(CMD_INFO)
        if len(r) < 4 or r[3] == 0:
            # A keymap that sends packets back as they are looks like SuperLumi with nothing filled in
            raise NotSuperLumiError('the keyboard does not support SuperLumi')
        if r[3] != PROTOCOL_VERSION:
            raise SuperLumiError(f"the keyboard speaks SuperLumi protocol {r[3]}, this tool {PROTOCOL_VERSION}")
        if len(r) < 17:
            raise SuperLumiError(f'the keyboard sent a short reply ({len(r)} bytes)')
        info = {
            'protocol': r[3],
            'max_image': struct.unpack_from('<H', r, 4)[0],
            'arena': struct.unpack_from('<H', r, 6)[0],
            'leds': r[8],
            'rows': r[9],
            'cols': r[10],
            'loaded': bool(r[11]),
            'runtime_error': bytecode.ERRORS[r[12]] if r[12] < len(bytecode.ERRORS) else r[12],
            'storage': bool(r[13]),
            'active': bool(r[14]),
            'bytecode': r[15],
            'confirm': r[16],
        }
        return info

    def upload(self, image_bytes, waiting=None, poll=CONFIRM_POLL):
        """Sends a compiled image and makes it the running script. If the keyboard wants it confirmed, checks that what
        it waits with is this image, calls waiting() and returns once the confirm key is pressed; raises SuperLumiError if
        it's cancelled."""
        image_bytes = bytes(image_bytes)
        self.send_image(image_bytes)
        try:
            self.confirm(image_bytes, waiting, poll)
        except SuperLumiError as e:
            # Losing the keyboard from COMMIT on, it may be blinking for this upload, or after a restart for another
            # program's: whatever blinks, it isn't this program asking any more
            if e.status is None and e.args[0] != DO_NOT_PRESS:
                raise SuperLumiError(f'{e}; {DO_NOT_PRESS_BLINKING}', reply=e.reply) from e
            raise

    def confirm(self, image_bytes, waiting, poll):
        """Commits the image sent, and if the keyboard waits for the confirm key, sees it through (see upload())."""
        token = self.commit(poll)
        if token is None:
            return
        # Other programs can write to the keyboard too; while it waits, nothing can change what it waits with
        try:
            same = self.read(len(image_bytes)) == image_bytes
        except SuperLumiError:
            same = False
        if not same:
            raise SuperLumiError(DO_NOT_PRESS)
        # A press before the blink has shown long enough doesn't count, so ask for one once the keyboard says the keys
        # count; and not at all if the upload ended meanwhile (only then does the key blink for nothing)
        while self.pending(token) and not self.keys_count:
            self.transport.idle(poll)
        if not self.keys_count:
            return
        if waiting:
            waiting()
        # For as long as the keyboard says it waits: it gives up by itself, after its own SUPERLUMI_CONFIRM_TIMEOUT
        while self.pending(token):
            time.sleep(poll)

    def send_image(self, image_bytes):
        """Sends an image to the keyboard (BEGIN and DATA), without committing it."""
        self.command(CMD_BEGIN, struct.pack('<H', len(image_bytes)))
        for offset in range(0, len(image_bytes), CHUNK):
            chunk = image_bytes[offset:offset + CHUNK]
            self.command(CMD_DATA, struct.pack('<HB', offset, len(chunk)) + chunk)

    def commit(self, poll=CONFIRM_POLL):
        """Commits the upload; returns its token if the keyboard waits for the confirm key, None if it runs."""
        # Only this program knows the token: the keyboard leaves it out of its replies, which every program sees
        token = secrets.randbits(32)
        deadline = time.monotonic() + COMMIT_RETRY
        while True:
            try:
                self.command(CMD_COMMIT, tagged(token))
                return None
            except SuperLumiError as e:
                if e.status == STATUS_PENDING:
                    return token
                # Shortly after an upload ends, the keyboard takes no new one
                if e.status != STATUS_COOLDOWN or time.monotonic() > deadline:
                    raise
            time.sleep(poll)

    def read(self, length):
        """Reads back the first length bytes of the upload."""
        data = b''
        while len(data) < length:
            count = min(CHUNK, length - len(data))
            reply = self.command(CMD_READ, struct.pack('<HB', len(data), count))
            if len(reply) < 6 + count:
                raise SuperLumiError('the keyboard sent back less of the upload than asked')
            data += bytes(reply[6:6 + count])
        return data

    def pending(self, token):
        """Returns True while the upload with this token waits for the confirm key, False once it runs; raises
        SuperLumiError if it didn't start."""
        self.keys_count = False
        try:
            self.command(CMD_CONFIRM, tagged(token))
        except SuperLumiError as e:
            if e.status == STATUS_PENDING:
                if len(e.reply) < 8:
                    raise SuperLumiError(f'the keyboard sent a short reply ({len(e.reply)} bytes)') from None
                self.keys_count = e.reply[7] == 1  # the blink has shown long enough for the keys to count
            if e.status == STATUS_NO_SCRIPT:
                raise SuperLumiError('the keyboard moved on to another upload (or restarted): do not press the blinking key for it', e.status, e.reply)
            if e.status != STATUS_PENDING:
                raise
            return True
        return False

    def save(self, image_bytes=None):
        """Saves the running script; with image_bytes, raises SuperLumiError if the script saved isn't that one."""
        reply = self.command(CMD_SAVE)
        if image_bytes is not None:
            image_bytes = bytes(image_bytes)
            if len(reply) < 7:
                raise SuperLumiError(f'the keyboard sent a short reply ({len(reply)} bytes)')
            if reply[3:7] != struct.pack('<H', len(image_bytes)) + image_bytes[-2:]:
                raise SuperLumiError('the keyboard saved another script than this one (did it restart after the upload?); upload it again with --save')

    def erase(self):
        self.command(CMD_ERASE)


def tagged(token):
    """A COMMIT or CONFIRM payload: a fresh tag, which the reply keeps, and the token, which it leaves out."""
    return struct.pack('<II', secrets.randbits(32), token)


class HidTransport:
    def __init__(self, path, timeout=1000):
        import hid
        self.device = hid.Device(path=path)
        self.timeout = timeout

    def idle(self, seconds):
        """Waits between polls, while the keyboard goes on."""
        time.sleep(seconds)

    def exchange(self, packet, skip=None):
        """Sends a packet and returns its reply; replies for which skip(reply) is true answer something else."""
        try:
            # Whatever arrived since the last exchange answers something else
            deadline = time.monotonic() + self.timeout / 1000
            while self.device.read(PACKET_SIZE, 0):
                if time.monotonic() > deadline:
                    raise SuperLumiError('the keyboard keeps sending reports; is another program using it?')
            # hidapi wants the report ID first; QMK's raw HID has none
            self.device.write(b'\0' + bytes(packet))
            deadline = time.monotonic() + self.timeout / 1000
            while True:
                left = int((deadline - time.monotonic()) * 1000)
                reply = self.device.read(PACKET_SIZE, max(left, 1)) if left > 0 else b''
                if not reply:
                    raise NotSuperLumiError('no reply from the keyboard')
                if not (skip and skip(reply)):
                    return reply
        except SuperLumiError:
            raise
        except Exception as e:  # hidapi's errors, such as the keyboard being unplugged
            # An unplugged keyboard often comes with the system's text for no error at all ("Success")
            detail = str(e)
            reason = f': {detail}' if detail and detail.lower() != 'success' else ''
            raise SuperLumiError(f'lost the connection to the keyboard (unplugged, or switched to another connection){reason}')

    def close(self):
        self.device.close()


def find_devices(vid=None, pid=None):
    """Raw HID interfaces that may be QMK keyboards."""
    import hid
    devices = []
    for dev in hid.enumerate(vid or 0, pid or 0):
        if dev.get('usage_page') == USAGE_PAGE and dev.get('usage') == USAGE:
            devices.append(dev)
    return devices
