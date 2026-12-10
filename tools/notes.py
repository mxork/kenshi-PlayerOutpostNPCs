#!/usr/bin/env python3
"""Project notes in a SQLite database (notes.sql at the repo root).

One row per finding / design decision / test result / status line, with a
timestamp, tags, its source and the section it came from.

  tools/notes.py search TERM...        full-text search (FTS5 syntax: evict AND item*)
  tools/notes.py search -t TAG [-t TAG] [TERM...]   rows with all these tags
  tools/notes.py tags                  tags with their row counts
  tools/notes.py show ID...            full rows
  tools/notes.py add -k KIND -t TAG [-t TAG...] [-s SECTION] [--ts ISO] TEXT
  tools/notes.py import FILE...        (one-off) split markdown notes into rows

KIND: finding, decision, test, status, rule, reference.
"""
import argparse
import datetime
import os
import re
import sqlite3
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DB = os.path.join(ROOT, 'notes.sql')

SCHEMA = '''
CREATE TABLE IF NOT EXISTS notes (
    id INTEGER PRIMARY KEY,
    ts TEXT NOT NULL,          -- ISO date or date-time the finding was made
    kind TEXT NOT NULL,        -- finding, decision, test, status, rule, reference
    section TEXT,              -- heading it came from / topic
    source TEXT,               -- file it was imported from, or 'session'
    body TEXT NOT NULL
);
CREATE TABLE IF NOT EXISTS note_tags (
    note_id INTEGER NOT NULL REFERENCES notes(id) ON DELETE CASCADE,
    tag TEXT NOT NULL,
    PRIMARY KEY (note_id, tag)
);
CREATE INDEX IF NOT EXISTS note_tags_tag ON note_tags(tag);
CREATE VIRTUAL TABLE IF NOT EXISTS notes_fts USING fts5(body, section, content='notes', content_rowid='id');
CREATE TRIGGER IF NOT EXISTS notes_ai AFTER INSERT ON notes BEGIN
    INSERT INTO notes_fts(rowid, body, section) VALUES (new.id, new.body, new.section);
END;
CREATE TRIGGER IF NOT EXISTS notes_ad AFTER DELETE ON notes BEGIN
    INSERT INTO notes_fts(notes_fts, rowid, body, section) VALUES ('delete', old.id, old.body, old.section);
END;
CREATE TRIGGER IF NOT EXISTS notes_au AFTER UPDATE ON notes BEGIN
    INSERT INTO notes_fts(notes_fts, rowid, body, section) VALUES ('delete', old.id, old.body, old.section);
    INSERT INTO notes_fts(rowid, body, section) VALUES (new.id, new.body, new.section);
END;
'''


def connect():
    db = sqlite3.connect(DB)
    db.execute('PRAGMA foreign_keys = ON')
    db.executescript(SCHEMA)
    return db


def add_row(db, ts, kind, section, source, body, tags):
    cur = db.execute('INSERT INTO notes(ts, kind, section, source, body) VALUES (?,?,?,?,?)',
                     (ts, kind, section, source, body))
    for t in sorted(set(tags)):
        db.execute('INSERT OR IGNORE INTO note_tags VALUES (?,?)', (cur.lastrowid, t))
    return cur.lastrowid


# ---- import: tags from keywords (a row gets every tag whose pattern matches
# its section heading or body; 'general' if none)

TAG_RULES = [
    ('visitors', r'visitor|bar squad|bar flies|spawnTheBarFlies|bar fl'),
    ('wandering', r'wander'),
    ('unloaded-sim', r'unloaded (platoon|simulation|update|squad)|updateUnloaded|UPJOB'),
    ('spawn-nodes', r'spawn node|LocationNode|node census|NodeList|0x38aec0'),
    ('town-panel', r'town ?panel|TownPanel'),
    ('ai-packages', r'AI package|AI_PACKAGE|replacementAI|replaceAIPackage|addPackages|Blackboard|Resident AI'),
    ('evict', r'\bevict'),
    ('add-resident', r'\badd\b.*resident|Add resident|populateBuilding|setupLevelData|\badd:'),
    ('picker', r'picker|dropdown|combo|slider'),
    ('presets', r'preset|INSTANCE_COLLECTION|interior layout|layout name'),
    ('furniture', r'furniture'),
    ('items', r'\bitems?\b|ITEM_PLACEMENT_GROUP|item group|itemGroup'),
    ('interior', r'interior'),
    ('ownership', r'owner|setFaction|disown|Nameless|ownerships'),
    ('save-load', r'\bsaves?\b|\bsaved\b|\breload|quickload|quicksave|loadState|saveState|after (a|the) load|load (a|the) save'),
    ('save-format', r'GAMESTATE|sdata|save format|\.platoon|zone\.\d|save key|PON visitor squads'),
    ('residents', r'resident'),
    ('designation', r'designation'),
    ('access', r'public|isPublic|opening hours|lock'),
    ('squad-composition', r'composition|num random chars|housemates|leaderless|regenerates|createRandomSquad'),
    ('factions', r'faction'),
    ('towns', r'\btowns?\b|TOWN record|player town|outpost'),
    ('gates', r'\bgate'),
    ('ui', r'\bUI\b|window|button|MyGUI|panel|Kenshi_|layout|tick|toggle|widget'),
    ('options', r'settings\.ini|options window|Options|setting'),
    ('release', r'\brelease|upload|Workshop|version `?0\.\d|^0\.\d|steam_description|README'),
    ('steamcmd', r'steamcmd'),
    ('test-automation', r'test\.sh|automated test|test case|testpon|test automation|gamescope|headless'),
    ('hooks', r'\bhook'),
    ('re-exe', r'0x[0-9a-f]{5,}|decompil|vtable|RTTI|Ghidra|\bRVA\b'),
    ('game-data', r'gamedata|\.base\b|rebirth\.mod|Dialogue\.mod|fcs\.py|FCS record|SQUAD_TEMPLATE|CHARACTER'),
    ('compat', r'compat|Better Physics|Fall Damage'),
    ('kenshilib', r'KenshiLib|header clash|Include/'),
    ('hands', r'\bhands?\b'),
    ('crash-hang', r'crash|\bhung\b|\bhangs?\b|deadlock|race'),
    ('logging', r'\blog(ged|s|ging)?\b|ponlog'),
    ('wipe', r'wipe'),
    ('git', r'\bgit\b|branch|commit|push'),
    ('paths', r'steamuser|AppData|\bpfx\b|~/\.local|Kenshi/mods'),
    ('other-mods', r'KenshiCoop|SquadAutonomy|Rename Buildings|sparring'),
]
TAG_RES = [(t, re.compile(p, re.I)) for t, p in TAG_RULES]

DATE_RE = re.compile(r'(20\d\d-\d\d-\d\d)')
TIME_RE = re.compile(r'(?:^|\b)(?:Run|run|log|Log|at|\()\s*(\d{1,2}):(\d\d)\b')


def kind_of(section, body):
    s, b = section.lower(), body.lower()
    if re.match(r'(run \d+|run \d\d:\d\d|tested|dry run)', b) or 'test case' in b or \
            re.search(r'\b(passes|pass|passed|works \(user|failed)\b', b):
        return 'test'
    if 'decision' in s or 'goals' in s or re.search(r'\(user\b|user:|\buser\)|user asked|at the user|user\'s (choice|request|spec)', b):
        return 'decision'
    if re.match(r'(\d\.\d|release)', s) or re.search(r'\b(installed|built, not installed|uploaded|committed)\b', b[:200]):
        return 'status'
    if s in ('paths', 'header clashes', 'hand comparison') or re.match(r'never |rules?', b):
        return 'rule'
    return 'finding'


def chunks(text):
    """Paragraphs; a list of top-level '- ' bullets becomes one chunk each."""
    out = []
    for para in re.split(r'\n\s*\n', text):
        para = para.strip('\n')
        if not para.strip():
            continue
        lines = para.split('\n')
        if sum(1 for l in lines if l.startswith('- ')) >= 2:
            cur, lead = [], []
            for l in lines:
                if l.startswith('- '):
                    if cur:
                        out.append('\n'.join(cur))
                    cur = [l]
                elif cur:
                    cur.append(l)
                else:
                    lead.append(l)
            if cur:
                out.append('\n'.join(cur))
            if lead:
                out.insert(len(out) - sum(1 for l in lines if l.startswith('- ')), '\n'.join(lead))
        else:
            out.append(para)
    return out


MARKER = re.compile(r'(Run \d|Run \d\d:\d\d|Next|Now |Fix|Cause|User|Installed|Built|Replaced|'
                    r'Instead|Answers|Conclusion|Unknown|Open question|Log |Data|Composition|'
                    r'Housemates|Evict|Esc |Preset|Building role|Access|Faction filter|Merchant list|'
                    r'No vendors|Interior labels|Picker layout|Late |Items|Run|Repro|Static reading|'
                    r'Save comparison|Decompiled|Diagnostic|Branches|Item groups|Answer|Removal|'
                    r'Addition|Their calls|Follow-up|So |Test|Launch|Findings|Options|Town panel|'
                    r'Player towns|Plan|Only caller|Spawn|Persistence|Start:|Leave:|Unloaded|AI package|'
                    r'Bar squads|Saved|Squads|Tests|Open:|Faction|Kinds|Filters|Squad labels|Node census|'
                    r'The made|Add spawns)')
SENT = re.compile(r'(?<=[.;:)])\s+(?=[A-Z`"(\-])')


def split_long(c, soft=380, hard=800):
    """Long chunks into pieces at sentence ends, cut before a new topic."""
    if len(c) <= hard:
        return [c]
    sents = SENT.split(c)
    out, cur = [], ''
    for s_ in sents:
        if cur and ((len(cur) >= soft and MARKER.match(s_)) or len(cur) + len(s_) > hard):
            out.append(cur)
            cur = s_
        else:
            cur = (cur + ' ' + s_) if cur else s_
    if cur:
        out.append(cur)
    return out


def import_file(db, path, default_date):
    text = open(path).read()
    source = os.path.basename(path)
    parts = re.split(r'^(#{1,3} .*)$', text, flags=re.M)
    section, date, n = os.path.splitext(source)[0], default_date, 0
    pending = parts[0]
    blocks = [(section, pending)]
    for i in range(1, len(parts), 2):
        blocks.append((parts[i].lstrip('#').strip(), parts[i + 1]))
    for heading, body in blocks:
        m = DATE_RE.search(heading)
        if m:
            date = m.group(1)
        for whole in chunks(body):
          wd = DATE_RE.search(whole)
          wt = TIME_RE.search(whole)
          for c in split_long(whole):
            d = DATE_RE.search(c) or wd
            t = TIME_RE.search(c) or (wt if not DATE_RE.search(c) else None)
            day = d.group(1) if d else date
            ts = '%sT%02d:%s' % (day, int(t.group(1)), t.group(2)) if t and int(t.group(1)) < 24 else day
            hay = heading + '\n' + c
            tags = [tag for tag, rx in TAG_RES if rx.search(hay)]
            if not tags:
                tags = ['general']
            add_row(db, ts, kind_of(heading, c), heading, source, c, tags)
            n += 1
    return n


def show(rows, full):
    for r in rows:
        nid, ts, kind, section, source, body, tags = r
        if full:
            print('#%d  %s  %s  [%s]  (%s / %s)\n%s\n' % (nid, ts, kind, tags, source, section, body))
        else:
            first = ' '.join(body.split())
            print('#%d %s %s [%s] %s' % (nid, ts, kind, tags, first[:220] + ('...' if len(first) > 220 else '')))


SELECT = '''SELECT n.id, n.ts, n.kind, n.section, n.source, n.body,
    (SELECT group_concat(tag, ',') FROM note_tags WHERE note_id = n.id) FROM notes n'''


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest='cmd', required=True)
    s = sub.add_parser('search')
    s.add_argument('-t', '--tag', action='append', default=[])
    s.add_argument('-k', '--kind')
    s.add_argument('-f', '--full', action='store_true', help='whole rows')
    s.add_argument('-n', '--limit', type=int, default=40)
    s.add_argument('terms', nargs='*')
    sub.add_parser('tags')
    sh = sub.add_parser('show')
    sh.add_argument('ids', nargs='+', type=int)
    a = sub.add_parser('add')
    a.add_argument('-k', '--kind', required=True,
                   choices=['finding', 'decision', 'test', 'status', 'rule', 'reference'])
    a.add_argument('-t', '--tag', action='append', required=True)
    a.add_argument('-s', '--section', default='')
    a.add_argument('--ts', default=datetime.datetime.now().strftime('%Y-%m-%dT%H:%M'))
    a.add_argument('text')
    i = sub.add_parser('import')
    i.add_argument('--date', default='2026-12-06')
    i.add_argument('files', nargs='+')
    args = ap.parse_args()
    db = connect()
    if args.cmd == 'import':
        for f in args.files:
            print(f, import_file(db, f, args.date), 'rows')
        db.commit()
    elif args.cmd == 'add':
        nid = add_row(db, args.ts, args.kind, args.section, 'session', args.text, args.tag)
        db.commit()
        print('added #%d' % nid)
    elif args.cmd == 'tags':
        for tag, n in db.execute('SELECT tag, count(*) FROM note_tags GROUP BY tag ORDER BY count(*) DESC'):
            print('%5d %s' % (n, tag))
    elif args.cmd == 'show':
        rows = [db.execute(SELECT + ' WHERE n.id = ?', (x,)).fetchone() for x in args.ids]
        show([r for r in rows if r], True)
    else:
        where, params = [], []
        for t in args.tag:
            where.append('n.id IN (SELECT note_id FROM note_tags WHERE tag = ?)')
            params.append(t)
        if args.kind:
            where.append('n.kind = ?')
            params.append(args.kind)
        if args.terms:
            where.append('n.id IN (SELECT rowid FROM notes_fts WHERE notes_fts MATCH ?)')
            params.append(' '.join(args.terms))
        q = SELECT + (' WHERE ' + ' AND '.join(where) if where else '') + ' ORDER BY n.ts, n.id LIMIT ?'
        params.append(args.limit)
        show(db.execute(q, params).fetchall(), args.full)


if __name__ == '__main__':
    main()
