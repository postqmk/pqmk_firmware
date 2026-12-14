"""The syntax tree node and the error shared by the SuperLumi compiler's stages.
"""


class Node:
    """A node of the parse tree (from the parser), the core tree (from the resolver) or the lowered tree (for the code
    generator); tok is anything with a line and col, which the node keeps for error messages.
    """
    def __init__(self, kind, tok, **fields):
        self.kind = kind
        self.line = tok.line
        self.col = tok.col
        self.__dict__.update(fields)


class CompileError(Exception):
    def __init__(self, message, line=1, col=1, filename='<script>'):
        super().__init__(message)
        self.message = message
        self.line = line
        self.col = col
        self.filename = filename

    def __str__(self):
        return f'{self.filename}:{self.line}:{self.col}: error: {self.message}'
