"""SuperLumi's parser: source text to a parse tree of Nodes (see qmk.superlumi.language for the language).
"""
import re

from qmk.superlumi.nodes import CompileError, Node

KEYWORDS = {'type', 'global', 'key', 'var', 'let', 'const', 'if', 'else', 'for', 'in', 'while', 'break', 'continue', 'return', 'init', 'update', 'render', 'color'}
SECTIONS = ('init', 'update', 'render')

TOKEN_RE = re.compile(r'''
    (?P<ws>[ \t\r]+|//[^\n]*)
  | (?P<nl>\n)
  | (?P<num>\d+(?:\.(?!\.)\d*)?|\.\d+)
  | (?P<id>[A-Za-z_]\w*)
  | (?P<op>\.\.|\+=|-=|\*=|/=|%=|==|!=|<=|>=|&&|\|\||[-+*/%!<>=(){}\[\],])
    ''', re.VERBOSE)

ASSIGN_OPS = ('=', '+=', '-=', '*=', '/=', '%=')


class Token:
    __slots__ = ('kind', 'text', 'line', 'col')

    def __init__(self, kind, text, line, col):
        self.kind = kind
        self.text = text
        self.line = line
        self.col = col


def tokenize(source, filename):
    tokens = []
    line, line_start, pos, depth = 1, 0, 0, 0
    while pos < len(source):
        m = TOKEN_RE.match(source, pos)
        col = pos - line_start + 1
        if not m:
            raise CompileError(f'invalid character {source[pos]!r}', line, col, filename)
        kind = m.lastgroup
        text = m.group()
        pos = m.end()
        if kind == 'nl':
            if depth == 0:
                tokens.append(Token('nl', text, line, col))
            line += 1
            line_start = pos
            continue
        if kind == 'ws':
            continue
        if kind == 'id' and text in KEYWORDS:
            kind = 'kw'
        if text in ('(', '['):
            depth += 1
        elif text in (')', ']'):
            depth = max(0, depth - 1)
        tokens.append(Token(kind, text, line, col))
    tokens.append(Token('eof', '', line, pos - line_start + 1))
    return tokens


# The compiler recurses through nested code: about 12 Python frames per level of brackets, calls or if expressions, and
# 2 per operator. These limits keep it well within the recursion limit compile_source() sets, which is low enough not
# to overflow the C stack on Python 3.10. No script that fits on the keyboard comes near them.
MAX_NESTING = 100
MAX_OPERATORS = 1024  # per expression


class Parser:
    def __init__(self, source, filename):
        self.filename = filename
        self.tokens = tokenize(source, filename)
        self.pos = 0
        self.nesting = 0
        self.expressions = 0  # expressions being parsed, nested ones included
        self.operators = 0  # in the outermost one

    def nested(self, tok):
        """Enters a level of nesting at tok; leave it with self.nesting -= 1."""
        self.nesting += 1
        if self.nesting > MAX_NESTING:
            self.error(f'the script is nested too deeply (more than {MAX_NESTING} levels)', tok)

    def error(self, message, tok=None):
        tok = tok or self.peek()
        raise CompileError(message, tok.line, tok.col, self.filename)

    def peek(self, offset=0):
        return self.tokens[min(self.pos + offset, len(self.tokens) - 1)]

    def next(self):
        tok = self.peek()
        self.pos += 1
        return tok

    def at(self, text, offset=0):
        tok = self.peek(offset)
        return tok.text == text and tok.kind in ('kw', 'op')

    def accept(self, text):
        if self.at(text):
            return self.next()
        return None

    def expect(self, text, what=None):
        if not self.at(text):
            found = self.peek().text.strip() or ('end of line' if self.peek().kind == 'nl' else 'end of file')
            self.error(f"expected '{text}'" + (f' {what}' if what else '') + f", found '{found}'")
        return self.next()

    def ident(self, what='a name'):
        tok = self.peek()
        if tok.kind != 'id':
            self.error(f'expected {what}')
        return self.next()

    def newlines(self):
        while self.peek().kind == 'nl':
            self.next()

    def end_of_line(self):
        tok = self.peek()
        if self.at('}') or tok.kind in ('nl', 'eof'):
            return
        # As in LumiScript, the next statement or declaration may follow on the same line
        if tok.kind == 'id' or (tok.kind == 'kw' and tok.text not in ('else', 'in')):
            return
        self.error('expected the end of the line')

    # Top level

    def program(self):
        program = {'type': None, 'consts': [], 'vars': [], 'sections': {}}
        self.newlines()
        while self.peek().kind != 'eof':
            tok = self.peek()
            if self.accept('type'):
                if program['type']:
                    self.error('program type already declared', tok)
                # LumiScript's static and animation; both compile the same here, as every script runs each frame
                name = self.ident('a program type')
                if name.text not in ('static', 'animation'):
                    self.error(f"unknown program type '{name.text}'", name)
                program['type'] = name.text
            elif self.accept('const'):
                name = self.ident('a constant name')
                self.expect('=')
                program['consts'].append(Node('const', name, name=name.text, value=self.expression()))
            elif self.at('global') or self.at('key'):
                storage = self.next().text
                self.expect('var', 'after ' + storage)
                name = self.ident('a variable name')
                dims = []
                while self.accept('['):
                    dims.append(self.expression())
                    self.expect(']')
                self.expect('=', 'after the variable name')
                program['vars'].append(Node('var', name, storage=storage, name=name.text, dims=dims, init=self.expression()))
            elif self.peek().kind == 'kw' and self.peek().text in SECTIONS:
                name = self.next().text
                if name in program['sections']:
                    self.error(f"section '{name}' already defined", tok)
                program['sections'][name] = self.block()
            else:
                self.error('expected type, const, global var, key var, init, update or render')
            self.end_of_line()
            self.newlines()
        if 'render' not in program['sections']:
            raise CompileError('a render section is required', 1, 1, self.filename)
        return program

    # Statements

    def block(self):
        self.nested(self.peek())
        self.expect('{')
        body = []
        self.newlines()
        while not self.at('}'):
            if self.peek().kind == 'eof':
                self.error("expected '}'")
            body.append(self.statement())
            self.end_of_line()
            self.newlines()
        self.next()
        self.nesting -= 1
        return body

    def statement(self):  # noqa: C901 one branch per statement
        tok = self.peek()
        if self.accept('let') or self.accept('var'):
            name = self.ident()
            self.expect('=')
            return Node(tok.text, name, name=name.text, value=self.expression())
        if self.accept('color'):
            return Node('color', tok, value=self.expression())
        if self.accept('if'):
            return self.if_statement(tok)
        if self.accept('for'):
            name = self.ident('a loop variable')
            self.expect('in')
            start = self.expression()
            self.expect('..')
            end = self.expression()
            return Node('for', tok, name=name.text, start=start, end=end, body=self.block())
        if self.accept('while'):
            cond = self.expression()
            return Node('while', tok, cond=cond, body=self.block())
        if self.accept('break') or self.accept('continue'):
            return Node(tok.text, tok)
        if self.accept('return'):
            return Node('return', tok)
        if tok.kind == 'id':
            target = self.postfix(self.next())
            op = self.peek()
            if op.kind == 'op' and op.text in ASSIGN_OPS:
                self.next()
                return Node('assign', tok, target=target, op=op.text, value=self.expression())
            self.error("expected '=' (only assignments can stand alone)", op)
        self.error('expected a statement')

    def if_statement(self, tok):
        cond = self.expression()
        then = self.block()
        other = []
        if self.accept('else'):
            other_tok = self.peek()
            if self.accept('if'):
                # An else if nests the rest of the chain
                self.nested(other_tok)
                other = [self.if_statement(other_tok)]
                self.nesting -= 1
            else:
                other = self.block()
        return Node('if', tok, cond=cond, then=then, other=other)

    # Expressions

    LEVELS = [['||'], ['&&'], ['==', '!='], ['<', '<=', '>', '>='], ['+', '-'], ['*', '/', '%']]

    def expression(self):
        if not self.expressions:
            self.operators = 0
        self.expressions += 1
        expr = self.binary(0)
        self.expressions -= 1
        return expr

    def binary(self, level):
        if level == len(self.LEVELS):
            return self.unary()
        left = self.binary(level + 1)
        while self.peek().kind == 'op' and self.peek().text in self.LEVELS[level]:
            op = self.next()
            self.operators += 1
            if self.operators > MAX_OPERATORS:
                self.error(f'this expression is too long (more than {MAX_OPERATORS} operators)', op)
            left = Node('binary', op, op=op.text, left=left, right=self.binary(level + 1))
        return left

    def unary(self):
        tok = self.peek()
        if self.accept('-') or self.accept('!'):
            self.nested(tok)
            operand = self.unary()
            self.nesting -= 1
            return Node('unary', tok, op=tok.text, operand=operand)
        return self.primary()

    def postfix(self, tok):
        if self.accept('('):
            self.nested(tok)
            args = []
            if not self.at(')'):
                args.append(self.expression())
                while self.accept(','):
                    args.append(self.expression())
            self.expect(')')
            self.nesting -= 1
            return Node('call', tok, name=tok.text, args=args)
        indices = []
        while self.at('['):
            self.nested(self.next())
            indices.append(self.expression())
            self.expect(']')
            self.nesting -= 1
        if indices:
            return Node('index', tok, name=tok.text, indices=indices)
        return Node('symbol', tok, name=tok.text)

    def primary(self):
        tok = self.peek()
        if tok.kind == 'num':
            self.next()
            return Node('num', tok, value=float(tok.text))
        if self.accept('if'):
            return self.if_expression(tok)
        if tok.kind == 'id':
            return self.postfix(self.next())
        if self.accept('('):
            self.nested(tok)
            expr = self.expression()
            self.expect(')')
            self.nesting -= 1
            return expr
        self.error('expected an expression')

    def if_expression(self, tok):
        self.nested(tok)
        cond = self.expression()
        then = self.value_block()
        self.newlines()
        self.expect('else', '(an if expression needs an else branch)')
        else_tok = self.peek()
        other = self.if_expression(else_tok) if self.accept('if') else self.value_block()
        self.nesting -= 1
        return Node('ifexpr', tok, cond=cond, then=then, other=other)

    def value_block(self):
        self.expect('{')
        self.newlines()
        value = self.expression()
        self.newlines()
        self.expect('}')
        return value
