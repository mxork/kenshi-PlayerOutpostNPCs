#!/usr/bin/env python3
"""Reads Kenshi FCS data files (.base/.mod) for exploring game data.

    python3 -I tools/fcs.py <file> [TYPE] [name-substring]

Prints records as JSON lines. Format worked out from the files; not complete.
"""
import json, struct, sys

TYPES = ("BUILDING CHARACTER WEAPON ARMOUR ITEM ANIMAL_ANIMATION ATTACHMENT RACE "
 "LOCATION WAR_SAVESTATE FACTION NULL_ITEM ZONE_MAP TOWN WORLDMAP_CHARACTER "
 "CHARACTER_APPEARANCE_OLD LOCATIONAL_DAMAGE COMBAT_TECHNIQUE DIALOGUE DIALOGUE_LINE "
 "TECHTREE RESEARCH AI_TASK AI_STATE ANIMATION STATS PERSONALITY CONSTANTS BIOMES "
 "BUILDING_PART INSTANCE_COLLECTION DIALOG_ACTION TEMPORARY_INFO MOD_FILENAME "
 "PLATOON GAMESTATE_BUILDING GAMESTATE_CHARACTER GAMESTATE_FACTION "
 "GAMESTATE_TOWN_INSTANCE_LIST STATE SAVED_STATE INVENTORY_STATE "
 "INVENTORY_ITEM_STATE REPEATABLE_BUILDING_PART_SLOT MATERIAL_SPEC "
 "MATERIAL_SPECS_COLLECTION CONTAINER MATERIAL_SPECS_CLOTHING "
 "GAMESTATE_BUILDING_INTERIOR VENDOR_LIST MATERIAL_SPECS_WEAPON WEAPON_MANUFACTURER "
 "SQUAD_TEMPLATE ROAD LOCATION_NODE COLOR_DATA CAMERA MEDICAL_STATE "
 "MEDICAL_PART_STATE FOLIAGE_LAYER FOLIAGE_MESH GRASS BUILDING_FUNCTIONALITY "
 "DAY_SCHEDULE NEW_GAME_STARTOFF GAMESTATE_CRAFTING CHARACTER_APPEARANCE "
 "GAMESTATE_AI WILDLIFE_BIRDS MAP_FEATURES DIPLOMATIC_ASSAULTS "
 "SINGLE_DIPLOMATIC_ASSAULT AI_PACKAGE DIALOGUE_PACKAGE GUN_DATA HUMAN_CHARACTER "
 "ANIMAL_CHARACTER UNIQUE_SQUAD_TEMPLATE FACTION_TEMPLATE AI_SCHEDULE WEATHER SEASON "
 "EFFECT ITEM_PLACEMENT_GROUP WORD_SWAPS NEST NEST_ITEM CHARACTER_PHYSICS_ATTACHMENT "
 "LIGHT HEAD BLUEPRINT SHOP_TRADER_CLASS FOLIAGE_BUILDING FACTION_CAMPAIGN "
 "GAMESTATE_TOWN BIOME_GROUP EFFECT_FOG_VOLUME FARM_DATA FARM_PART "
 "ENVIRONMENT_RESOURCES RACE_GROUP ARTIFACTS MAP_ITEM BUILDINGS_SWAP ITEMS_CULTURE "
 "ANIMATION_EVENT TUTORIAL CROSSBOW TERRAIN_DECALS AMBIENT_SOUND WORLD_EVENT_STATE "
 "LIMB_REPLACEMENT ANIMATION_FILE ____XXX___ OBJECT_TYPE_MAX ").split()


class R:
    def __init__(self, b, pos=0):
        self.b, self.p = b, pos
    def i(self):
        v = struct.unpack_from("<i", self.b, self.p)[0]; self.p += 4; return v
    def f(self):
        v = struct.unpack_from("<f", self.b, self.p)[0]; self.p += 4; return v
    def c(self):
        v = self.b[self.p]; self.p += 1; return v
    def s(self):
        n = self.i()
        if n < 0 or n > 1 << 20:
            raise ValueError("bad string length %d at %d" % (n, self.p))
        v = self.b[self.p:self.p + n].decode("utf-8", "replace"); self.p += n; return v


def tname(t):
    return TYPES[t] if 0 <= t < len(TYPES) else str(t)


def record(r):
    rec = {"_unk": r.i(), "type": tname(r.i()), "id": r.i(), "name": r.s(), "sid": r.s()}
    rec["_mode"] = r.i()
    for kind, rd in (("bool", lambda: bool(r.c())), ("float", r.f), ("int", r.i),
                     ("vec3", lambda: [r.f() for _ in range(3)]),
                     ("vec4", lambda: [r.f() for _ in range(4)]),
                     ("str", r.s), ("file", r.s)):
        n = r.i()
        for _ in range(n):
            k = r.s(); rec.setdefault(kind, {})[k] = rd()
    refs = {}
    for _ in range(r.i()):
        cat = r.s()
        refs[cat] = [[r.s(), r.i(), r.i(), r.i()] for _ in range(r.i())]
    if refs:
        rec["refs"] = refs
    inst = []
    for _ in range(r.i()):
        d = {"id": r.s(), "target": r.s(), "pos": [r.f() for _ in range(3)],
             "rot": [r.f() for _ in range(4)]}
        d["states"] = [r.s() for _ in range(r.i())]
        inst.append(d)
    if inst:
        rec["inst"] = inst
    return rec


def header(r):
    ver = r.i()
    if ver == 16:  # gamedata.base: like 17's header with no length
        h = {"modver": r.i(), "author": r.s(), "desc": r.s(), "deps": r.s(),
             "refs": r.s(), "flags": r.i()}
        return ver, h
    if ver == 17:
        h = {"len": r.i(), "modver": r.i(), "author": r.s(), "desc": r.s(),
             "deps": r.s(), "refs": r.s()}
        return ver, h
    if ver == 15:
        return ver, {}
    raise ValueError("version %d" % ver)


def read(path):
    b = open(path, "rb").read()
    r = R(b)
    ver, h = header(r)
    if ver == 17:
        r.p = 8 + h["len"]
        h["flags"] = r.i()
    if ver == 15:  # leveldata (.level): next free id, then the count
        h["nextid"] = r.i()
    n = r.i()
    out = []
    for _ in range(n):
        out.append(record(r))
    return out


if __name__ == "__main__":
    recs = read(sys.argv[1])
    want = sys.argv[2] if len(sys.argv) > 2 else None
    sub = sys.argv[3].lower() if len(sys.argv) > 3 else None
    for rec in recs:
        if want and rec["type"] != want:
            continue
        if sub and sub not in rec["name"].lower():
            continue
        print(json.dumps(rec, ensure_ascii=False))
