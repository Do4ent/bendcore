"""Resolve every conflict block of the given files as HEAD followed by theirs (lists, registrations, CSS,
message tables). Check the result by eye: duplicated keys or two edits of one expression need a hand merge."""
import re, sys
R = re.compile(r'<<<<<<< [^\n]*\n(.*?)=======\n(.*?)>>>>>>> [^\n]*\n', re.S)
for p in sys.argv[1:]:
    s = open(p, encoding='utf-8').read()
    n = len(R.findall(s))
    open(p, 'w', encoding='utf-8').write(R.sub(lambda m: m.group(1) + m.group(2), s))
    print(p, n, 'blocks')
