"""SuperLumi bytecode: opcodes, built-ins and the image format.

These tables mirror quantum/superlumi/superlumi_vm.h; a test checks they agree.
"""
import struct

MAGIC = b'SL'
VERSION = 3
HEADER_SIZE = 14

MAX_IMAGE = 2048
MAX_GLOBALS = 32
MAX_LOCALS = 32
MAX_ARRAYS = 6
STACK_SIZE = 16
NO_HANDLER = 0xFFFF

HANDLERS = ['update', 'render', 'init']

# Array element types: bytes (flags) and words (numbers)
TYPES = ['u8', 'i32']

DIM_NONE = 0x00
DIM_LEDS = 0xFD
DIM_ROWS = 0xFE
DIM_COLS = 0xFF
DIM_MAX_CONST = 250

OPS = {
    'push8': 0x01,
    'push16': 0x02,
    'push32': 0x03,
    'loadg': 0x04,
    'storeg': 0x05,
    'loadl': 0x06,
    'storel': 0x07,
    'loada': 0x08,
    'storea': 0x09,
    'var': 0x0A,
    'call': 0x0B,
    'teel': 0x0C,
    'varm': 0x0D,
    'addl': 0x0E,
    'add': 0x10,
    'sub': 0x11,
    'mul': 0x12,
    'div': 0x13,
    'mod': 0x14,
    'and': 0x15,
    'shl': 0x17,
    'shr': 0x18,
    'eq': 0x19,
    'ne': 0x1A,
    'lt': 0x1B,
    'le': 0x1C,
    'gt': 0x1D,
    'ge': 0x1E,
    'neg': 0x20,
    'lnot': 0x21,
    'bool': 0x22,
    'jmp': 0x30,
    'jz': 0x31,
    'jnz': 0x32,
    'ret': 0x38,
    'retv': 0x39,
    'jeq': 0x3A,
    'jne': 0x3B,
    'jlt': 0x3C,
    'jle': 0x3D,
    'jgt': 0x3E,
    'jge': 0x3F,
    'addi': 0x40,
    'muli': 0x41,
    'fmuli': 0x42,
    'andi': 0x43,
    'shli': 0x44,
    'shri': 0x45,
}

# Jumps, with their i16 offset from the next instruction; jeq..jge pop two values and compare them
JUMPS = ('jmp', 'jz', 'jnz', 'jeq', 'jne', 'jlt', 'jle', 'jgt', 'jge')
# What each instruction takes off the stack and puts on it, as the VM's verifier counts. None for what depends on the
# operand: loada and storea take an index per array dimension (storea also the value), call its function's arguments
STACK_EFFECTS = {
    'push8': (0, 1), 'push16': (0, 1), 'push32': (0, 1), 'loadg': (0, 1), 'storeg': (1, 0), 'loadl': (0, 1),
    'storel': (1, 0), 'loada': None, 'storea': None, 'var': (0, 1), 'call': None, 'teel': (1, 1), 'varm': (0, 1),
    'addl': (0, 0),
    'add': (2, 1), 'sub': (2, 1), 'mul': (2, 1), 'div': (2, 1), 'mod': (2, 1), 'and': (2, 1), 'shl': (2, 1),
    'shr': (2, 1), 'eq': (2, 1), 'ne': (2, 1), 'lt': (2, 1), 'le': (2, 1), 'gt': (2, 1), 'ge': (2, 1),
    'neg': (1, 1), 'lnot': (1, 1), 'bool': (1, 1),
    'jmp': (0, 0), 'jz': (1, 0), 'jnz': (1, 0), 'ret': (0, 0), 'retv': (1, 0),
    'jeq': (2, 0), 'jne': (2, 0), 'jlt': (2, 0), 'jle': (2, 0), 'jgt': (2, 0), 'jge': (2, 0),
    'addi': (1, 1), 'muli': (1, 1), 'fmuli': (1, 1), 'andi': (1, 1), 'shli': (1, 1), 'shri': (1, 1),
}  # yapf: disable

OPERAND_SIZES = {
    'push8': 1,
    'push16': 2,
    'push32': 4,
    'loadg': 1,
    'storeg': 1,
    'loadl': 1,
    'storel': 1,
    'loada': 1,
    'storea': 1,
    'var': 1,
    'call': 1,
    'teel': 1,
    'varm': 5,  # a VM value (u8), then the i32 it's multiplied by
    'addl': 5,  # a local (u8), then the i32 added to it
    'jmp': 2,
    'jz': 2,
    'jnz': 2,
    'jeq': 2,
    'jne': 2,
    'jlt': 2,
    'jle': 2,
    'jgt': 2,
    'jge': 2,
    'addi': 4,
    'muli': 4,
    'fmuli': 4,
    'andi': 4,
    'shli': 1,
    'shri': 1,
}

# Built-in values, in VM order
VARS = ['speed', 'hue', 'sat', 'leds', 'rows', 'cols', 'cx', 'cy', 'hits', 'led', 'x', 'y', 'dt', 'new_hits', 'host0', 'host1', 'host2', 'host3']

# Built-in functions and their number of arguments, in VM order
FUNCS = [
    ('rand', 0),
    ('abs', 1),
    ('min', 2),
    ('max', 2),
    ('clamp', 3),
    ('led_x', 1),
    ('led_y', 1),
    ('led_flags', 1),
    ('matrix_led', 2),
    ('hit_x', 1),
    ('hit_y', 1),
    ('hit_index', 1),
    ('hit_tick', 1),
    ('key_down', 1),
    ('mul', 2),
    ('div', 2),
    ('sin', 1),
    ('cos', 1),
    ('sqrt', 1),
    ('pow', 2),
    ('dist', 4),
    ('lerp', 3),
    ('round', 1),
    ('hsv', 3),
    ('rgb', 3),
    ('atan2', 2),
    ('rgb_raw', 3),
]

# A colour's flags, in its top byte (0xRRGGBB below): a raw colour skips the brightness curve
COLOR_RAW = 0x01000000

OP_NAMES = {value: name for name, value in OPS.items()}

FUNC_IDS = {name: index for index, (name, _) in enumerate(FUNCS)}
FUNC_ARITY = dict(FUNCS)
VAR_IDS = {name: index for index, name in enumerate(VARS)}

# Errors reported by the VM, in VM order
ERRORS = ['ok', 'size', 'magic', 'crc', 'limits', 'handler', 'opcode', 'operand', 'jump', 'stack', 'falloff', 'budget']


def instructions(code, start=0, end=None):
    """Yields (offset, name) for each instruction from start to end; a name of None, last, for an unknown opcode or one
    cut short."""
    end = len(code) if end is None else end
    pc = start
    while pc < end:
        name = OP_NAMES.get(code[pc])
        size = OPERAND_SIZES.get(name, 0)
        if name is None or pc + 1 + size > len(code):
            yield pc, None
            return
        yield pc, name
        pc += 1 + size


def crc16(data):
    """CRC-16/CCITT-FALSE, as the VM's crc16().
    """
    crc = 0xFFFF
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if crc & 0x8000 else (crc << 1)
            crc &= 0xFFFF
    return crc


class Image:
    """A compiled script, ready to be serialised.

    arrays: list of (type, dim1, dim2) with dims as DIM_* codes or constants (dim2 DIM_NONE for 1-D)
    handlers: dict of handler name to code offset
    """
    def __init__(self, code=b'', handlers=None, globals_=None, nlocals=0, arrays=None):
        self.code = bytes(code)
        self.handlers = handlers or {}
        self.globals = list(globals_ or [])
        self.nlocals = nlocals
        self.arrays = list(arrays or [])

    def to_bytes(self):
        body = bytearray()
        body += MAGIC
        body += bytes([VERSION, len(self.globals), self.nlocals, len(self.arrays)])
        body += b'\0\0'  # length, filled in below
        for name in HANDLERS:
            body += struct.pack('<H', self.handlers.get(name, NO_HANDLER))
        for value in self.globals:
            body += struct.pack('<i', to_i32(value))
        for type_, dim1, dim2 in self.arrays:
            body += bytes([TYPES.index(type_), dim1, dim2])
        body += self.code
        struct.pack_into('<H', body, 6, len(body) + 2)
        body += struct.pack('<H', crc16(body))
        return bytes(body)


def to_i32(value):
    value &= 0xFFFFFFFF
    return value - 0x100000000 if value & 0x80000000 else value


class AssemblerError(Exception):
    pass


def assemble(text):
    """Assembles SuperLumi assembly into an Image. Used by tests.

        .global 5           a global with its initial value
        .locals 3
        .array u8 leds      an array (dims: a number, leds, rows or cols; two for 2-D)
        .update / .render / .init   the next instruction starts that handler
        name:               a label
        op [operand]        operands: numbers, labels (jumps), built-in names (var, call)
        varm name number    a VM value times a number
        addl slot number    adds a number to a local
    """
    globals_ = []
    arrays = []
    nlocals = 0
    handlers = {}
    labels = {}
    pending = []  # (handler names) waiting for the next instruction
    instructions = []  # (offset, op, operand, line number)
    offset = 0

    dims = {'leds': DIM_LEDS, 'rows': DIM_ROWS, 'cols': DIM_COLS}

    for number, raw in enumerate(text.splitlines(), 1):
        line = raw.split(';', 1)[0].strip()
        if not line:
            continue
        if line.endswith(':'):
            labels[line[:-1]] = offset
            continue
        parts = line.split()
        if parts[0] == '.global':
            globals_.append(int(parts[1], 0))
        elif parts[0] == '.locals':
            nlocals = int(parts[1], 0)
        elif parts[0] == '.array':
            sizes = [dims[d] if d in dims else int(d, 0) for d in parts[2:]]
            arrays.append((parts[1], sizes[0], sizes[1] if len(sizes) > 1 else DIM_NONE))
        elif parts[0][1:] in HANDLERS and parts[0][0] == '.':
            pending.append(parts[0][1:])
        elif parts[0] in OPS:
            for name in pending:
                handlers[name] = offset
            pending = []
            operand = ' '.join(parts[1:]) if len(parts) > 1 else None
            instructions.append((offset, parts[0], operand, number))
            offset += 1 + OPERAND_SIZES.get(parts[0], 0)
        else:
            raise AssemblerError(f'line {number}: unknown {parts[0]}')

    code = bytearray()
    for start, op, operand, number in instructions:
        code.append(OPS[op])
        if OPERAND_SIZES.get(op, 0):
            if operand is None:
                raise AssemblerError(f'line {number}: {op} needs an operand')
            code += _operand(op, operand, start, labels)
    return Image(code, handlers, globals_, nlocals, arrays)


def _operand(op, operand, start, labels):
    """An assembly instruction's operand bytes."""
    if op in JUMPS:
        target = labels[operand] if operand in labels else int(operand, 0)
        return struct.pack('<h', target - (start + 3))
    if op == 'var':
        return bytes([VAR_IDS[operand] if operand in VAR_IDS else int(operand, 0)])
    if op == 'varm':
        name, factor = operand.split()
        return bytes([VAR_IDS[name] if name in VAR_IDS else int(name, 0)]) + struct.pack('<i', to_i32(int(factor, 0)))
    if op == 'addl':
        slot, value = operand.split()
        return bytes([int(slot, 0)]) + struct.pack('<i', to_i32(int(value, 0)))
    if op == 'call':
        return bytes([FUNC_IDS[operand] if operand in FUNC_IDS else int(operand, 0)])
    size = OPERAND_SIZES[op]
    value = int(operand, 0)
    fmt = {1: '<b' if op == 'push8' else '<B', 2: '<h', 4: '<i'}[size]
    return struct.pack(fmt, to_i32(value) if size == 4 else value)
