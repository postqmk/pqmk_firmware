"""Tests for `qmk bootloader`, with a stand-in for hidapi."""
import types

import pytest

from qmk.cli.bootloader import BOOTLOADER_ID, BootloaderError, find_keyboard, parse_device, request_bootloader

KEYBOARD = {'path': b'/dev/hidraw1', 'vendor_id': 0x342d, 'product_id': 0xe45c, 'usage_page': 0xFF60, 'usage': 0x61, 'product_string': 'R87'}


class FakeKeyboard:
    """An opened raw HID interface: answers each write with the given reports, or fails on writing or reading."""
    def __init__(self, *answers, fail=None, fail_read=None, waiting=(), chatty=False):
        self.answers = list(answers)
        self.pending = list(waiting)
        self.fail = fail
        self.fail_read = fail_read
        self.chatty = chatty  # sends reports all the time
        self.written = []

    def write(self, data):
        self.written.append(bytes(data))
        if self.fail:
            raise self.fail
        self.pending += self.answers

    def read(self, size, timeout):
        if self.fail_read:
            raise self.fail_read
        if self.chatty:
            return b'\x01' * 32
        return self.pending.pop(0) if self.pending else b''


def fake_hid(*devices):
    return types.SimpleNamespace(enumerate=lambda vid, pid: [dev for dev in devices if vid in (0, dev['vendor_id']) and pid in (0, dev['product_id'])])


def test_request_sends_vias_bootloader_jump():
    keyboard = FakeKeyboard(bytes([BOOTLOADER_ID]).ljust(32, b'\0'), waiting=[b'\x01' * 32])
    request_bootloader(keyboard)
    assert keyboard.written == [b'\0' + bytes([0x0B]) + b'\0' * 31]  # report ID, then the request


@pytest.mark.parametrize(
    'answers, message',
    [
        ([bytes([0xFF]).ljust(32, b'\0')], 'built without RAW_HID_BOOTLOADER_ENABLE'),  # VIA: the request, marked unknown
        ([], 'no answer from the keyboard'),  # no VIA, and no RAW_HID_BOOTLOADER_ENABLE
    ]
)
def test_request_refused(answers, message):
    with pytest.raises(BootloaderError, match=message):
        request_bootloader(FakeKeyboard(*answers), timeout=0.05)


def test_request_skips_answers_to_others():
    other = bytes([0xF5, 0x00]).ljust(32, b'\0')  # SuperLumi answering another program
    request_bootloader(FakeKeyboard(other, bytes([BOOTLOADER_ID]).ljust(32, b'\0')))


def test_only_the_whole_echo_counts():
    # Another protocol's answer can start with 0x0B too, such as System76's LED command reporting an error in byte 1:
    # that's no restart
    system76 = bytes([0x0B, 0x01]).ljust(32, b'\0')
    with pytest.raises(BootloaderError, match='no answer from the keyboard'):
        request_bootloader(FakeKeyboard(system76), timeout=0.05)


@pytest.mark.parametrize('when', ['write', 'read'])
def test_lost_connection_is_no_restart(when):
    # The keyboard answers before it restarts, so losing it, before or after the request went out, proves nothing
    keyboard = FakeKeyboard(**{'fail' if when == 'write' else 'fail_read': OSError('device disconnected')})
    with pytest.raises(BootloaderError, match='lost the connection to the keyboard before it answered: device disconnected'):
        request_bootloader(keyboard)


def test_a_keyboard_that_keeps_sending_is_an_error():
    with pytest.raises(BootloaderError, match='keeps sending reports'):
        request_bootloader(FakeKeyboard(chatty=True), timeout=0.05)


def test_finds_the_one_keyboard():
    other_interface = dict(KEYBOARD, path=b'/dev/hidraw0', usage_page=0x0001, usage=0x06)
    assert find_keyboard(fake_hid(other_interface, KEYBOARD)) is KEYBOARD


def test_does_not_guess_among_keyboards():
    # Restarting needs no confirmation on the keyboard, so with two it asks which
    twin = dict(KEYBOARD, path=b'/dev/hidraw2')
    hid = fake_hid(KEYBOARD, twin)
    with pytest.raises(BootloaderError, match='more than one keyboard found .*/dev/hidraw1.*/dev/hidraw2.*--path'):
        find_keyboard(hid)
    with pytest.raises(BootloaderError, match='more than one keyboard found'):
        find_keyboard(hid, '342d:e45c')
    assert find_keyboard(hid, path='/dev/hidraw2') is twin
    with pytest.raises(BootloaderError, match='no keyboard with raw HID at /dev/hidraw3'):
        find_keyboard(hid, path='/dev/hidraw3')


def test_no_keyboard():
    with pytest.raises(BootloaderError, match='no keyboard with raw HID found'):
        find_keyboard(fake_hid(KEYBOARD), '1234:5678')


def test_an_id_of_zero_is_that_id():
    # hidapi takes 0 for any ID; a keyboard whose PID really is 0 mustn't stand for another of the same vendor
    pid_zero = dict(KEYBOARD, product_id=0x0000, path=b'/dev/hidraw5')
    with pytest.raises(BootloaderError, match='no keyboard with raw HID found'):
        find_keyboard(fake_hid(KEYBOARD), '342d:0000')
    assert find_keyboard(fake_hid(KEYBOARD, pid_zero), '342d:0') is pid_zero


@pytest.mark.parametrize('text', ['342d', '342d:e45c:1', 'zz:e45c', '12345:1'])
def test_device_must_be_vid_and_pid(text):
    with pytest.raises(BootloaderError, match='not a USB ID'):
        parse_device(text)
