"""Resolve merge conflicts in an append-only log (default docs/PROJECT_LOG.md) by keeping both sides."""
import sys
p = sys.argv[1] if len(sys.argv) > 1 else 'docs/PROJECT_LOG.md'
s = open(p, encoding='utf-8').read()
while '<<<<<<< ' in s:
    a = s.index('<<<<<<< '); b = s.index('\n=======\n', a); c = s.index('\n>>>>>>> ', b); ce = s.index('\n', c + 1) + 1
    head = s[s.index('\n', a) + 1:b + 1]; theirs = s[b + 9:c + 1]
    s = s[:a] + head.rstrip('\n') + '\n\n' + theirs.rstrip('\n') + '\n' + s[ce:]
open(p, 'w', encoding='utf-8').write(s)
