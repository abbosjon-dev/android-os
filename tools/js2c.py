#!/usr/bin/env python3
"""JavaScript faylini C satr massiviga aylantiradi: js2c.py kirish.js chiqish.c nom"""
import sys

src, dst, name = sys.argv[1], sys.argv[2], sys.argv[3]
data = open(src, encoding='utf-8').read().encode('utf-8')
out = ['/* Avtomatik yaratilgan: tools/js2c.py %s — qo\'lda tahrirlamang. */' % src.split('/')[-1],
       'const char %s[] = {' % name]
for i in range(0, len(data), 20):
    out.append('    ' + ', '.join(str(b) for b in data[i:i + 20]) + ',')
out.append('    0\n};\n')
open(dst, 'w').write('\n'.join(out))
