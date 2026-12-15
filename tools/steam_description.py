"""Writes steam_description.txt (Steam markup) from README.md, without the
Building section and the sections in LEAVE_OUT (Steam's 8000 characters),
plus a source link. Usage: python3 -I tools/steam_description.py"""
import re

SOURCE = 'https://github.com/mxork/kenshi-PlayerOutpostNPCs'


def inline(s):
    s = re.sub(r'\*\*(.+?)\*\*', r'[b]\1[/b]', s)
    s = re.sub(r'(?<![\w*])\*([^*]+)\*(?!\w)', r'[i]\1[/i]', s)
    s = re.sub(r'\[([^\]]+)\]\(([^)]+)\)', r'[url=\2]\1[/url]', s)
    s = re.sub(r'<(https?://[^>]+)>', r'[url=\1]\1[/url]', s)
    return re.sub(r'`([^`]+)`', r'\1', s)


def blocks(md):
    """Lines, with wrapped paragraphs and list items joined."""
    out, code = [], False
    for line in md.split('\n'):
        if line.startswith('```'):
            code = not code
            out.append(('code' if code else 'endcode', line))
        elif code:
            out.append(('raw', line))
        elif line.startswith(('- ', '* ', '#', '|')) or not line.strip() \
                or re.match(r'\d+\. ', line):
            out.append(('line', line))
        elif out and out[-1][0] == 'line' and out[-1][1].strip() \
                and not out[-1][1].startswith(('#', '|')):
            out[-1] = ('line', out[-1][1] + ' ' + line.strip())
        else:
            out.append(('line', line))
    return out


def convert(md):
    out, inlist, ordered, intable = [], False, False, False
    for kind, line in blocks(md):
        if kind in ('code', 'endcode', 'raw'):
            out.append({'code': '[code]', 'endcode': '[/code]'}.get(kind, line))
            continue
        item = re.match(r'(- |\* |\d+\. )(.*)', line)
        if item:
            num = item.group(1)[0].isdigit()
            if not inlist:
                out.append('[olist]' if num else '[list]')
                inlist, ordered = True, num
            out.append('[*]' + inline(item.group(2)))
            continue
        if inlist:
            out.append('[/olist]' if ordered else '[/list]')
            inlist = False
        if line.startswith('|'):
            cells = [c.strip() for c in line.strip().strip('|').split('|')]
            if set(''.join(cells)) <= set('-: '):
                continue
            if not intable:
                out.append('[table]')
                intable = True
            out.append('[tr]' + ''.join('[td]%s[/td]' % inline(c) for c in cells) + '[/tr]')
            continue
        if intable:
            out.append('[/table]')
            intable = False
        heading = re.match(r'(#+) (.*)', line)
        if heading:
            level = min(len(heading.group(1)), 3)
            out.append('[h%d]%s[/h%d]' % (level, inline(heading.group(2)), level))
            continue
        out.append(inline(line))
    if inlist:
        out.append('[/olist]' if ordered else '[/list]')
    if intable:
        out.append('[/table]')
    return re.sub(r'\n{3,}', '\n\n', '\n'.join(out)).strip() + '\n'


md = open('README.md', encoding='utf-8').read()
md = md.split('\n## Building')[0].rstrip()
# sections only on GitHub (user, 2026-12-14): a heading line to the next
# heading of the same or a higher level
LEAVE_OUT = ('Town squads', 'Transferring ownership')
out, skip = [], None
for line in md.split('\n'):
    h = re.match(r'(#+) (.*)', line)
    if h and skip is not None and len(h.group(1)) <= skip:
        skip = None
    if h and h.group(2).strip() in LEAVE_OUT:
        skip = len(h.group(1))
    if skip is None:
        out.append(line)
md = '\n'.join(out).rstrip()
if SOURCE not in md:
    md += '\n\n[Source](%s) (GPLv3).\n' % SOURCE
open('steam_description.txt', 'w', encoding='utf-8').write(convert(md))
