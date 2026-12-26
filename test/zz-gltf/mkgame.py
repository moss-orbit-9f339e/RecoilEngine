#!/usr/bin/env python3
"""Test only. Writes a tiny game with glTF unit models for a headless run on the engine's blank map.
Usage: mkgame.py OUTDIR VARIANT
Variants:
  main     three models as buildings plus 24 moving units, 1800 frames
  noasset  a .gltf without the "asset" member, 240 frames
  noidx, idx8, idx32, scaled, attrs   one more model each, 240 frames
Everything here is generated; nothing comes from a game."""
import json, struct, sys, base64, math
from pathlib import Path

def box(cx, cy, cz, h):
    P = []; N = []; U = []; I = []
    for ax in range(3):
        for sg in (-1, 1):
            n = [0, 0, 0]; n[ax] = sg; a, b = (ax + 1) % 3, (ax + 2) % 3
            if sg < 0: a, b = b, a
            base = len(P)
            for u, v in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                p = [0, 0, 0]; p[ax] = sg * h; p[a] = u * h; p[b] = v * h
                P.append((cx + p[0], cy + p[1], cz + p[2])); N.append(tuple(map(float, n)))
                U.append(((u + 1) / 2 * 0.5 + 0.25, (v + 1) / 2 * 0.5 + 0.25))
            I += [base, base + 1, base + 2, base, base + 2, base + 3]
    return P, N, U, I

def join(parts):
    P = []; N = []; U = []; I = []
    for p, n, u, i in parts:
        o = len(P); P += p; N += n; U += u; I += [o + x for x in i]
    return P, N, U, I

def build(meshes, name, nodes=None, extra=None, index='H', attrs=False):
    """meshes: list of meshes, each a list of primitives (P, N, U, I). index: 'B', 'H', 'I' or None (no index list)."""
    blob = b''; views = []; acc = []; gm = []
    def add(data, target, comp, typ, count, more=None):
        nonlocal blob
        while len(blob) % 4: blob += b'\0'
        views.append({'buffer': 0, 'byteOffset': len(blob), 'byteLength': len(data), 'target': target}); blob += data
        a = {'bufferView': len(views) - 1, 'componentType': comp, 'count': count, 'type': typ}
        if more: a.update(more)
        acc.append(a); return len(acc) - 1
    for mi, prims in enumerate(meshes):
        gp = []
        for P, N, U, I in prims:
            if index is None:      # every triangle gets its own three vertices
                P = [P[i] for i in I]; N = [N[i] for i in I]; U = [U[i] for i in I]
            mm = {'min': [min(p[k] for p in P) for k in range(3)], 'max': [max(p[k] for p in P) for k in range(3)]}
            at = {'POSITION': add(b''.join(struct.pack('<3f', *p) for p in P), 34962, 5126, 'VEC3', len(P), mm),
                  'NORMAL': add(b''.join(struct.pack('<3f', *n) for n in N), 34962, 5126, 'VEC3', len(N)),
                  'TEXCOORD_0': add(b''.join(struct.pack('<2f', *u) for u in U), 34962, 5126, 'VEC2', len(U))}
            if attrs:
                T = [((0.0, 0.0, 1.0) if abs(n[2]) < 0.5 else (1.0, 0.0, 0.0)) + (1.0,) for n in N]
                at['TANGENT'] = add(b''.join(struct.pack('<4f', *t) for t in T), 34962, 5126, 'VEC4', len(T))
                at['TEXCOORD_1'] = add(b''.join(struct.pack('<2f', 1 - u[0], u[1] / 2) for u in U), 34962, 5126, 'VEC2', len(U))
                C = [((i * 37) % 256, (i * 91) % 256, (i * 13) % 256, 255) for i in range(len(P))]
                at['COLOR_0'] = add(b''.join(struct.pack('<4B', *c) for c in C), 34962, 5121, 'VEC4', len(C), {'normalized': True})
            p = {'attributes': at, 'mode': 4}
            if index is not None:
                comp = {'B': 5121, 'H': 5123, 'I': 5125}[index]
                p['indices'] = add(struct.pack('<%d%s' % (len(I), index), *I), 34963, comp, 'SCALAR', len(I))
            gp.append(p)
        gm.append({'name': '%s_mesh%d' % (name, mi), 'primitives': gp})
    while len(blob) % 4: blob += b'\0'
    g = {'asset': {'version': '2.0', 'generator': 'test file'}, 'scene': 0,
         'scenes': [{'name': name, 'nodes': [0], 'extras': dict({'tex1': 'gltftest1.png', 'tex2': 'gltftest2.png'}, **(extra or {}))}],
         'nodes': nodes or [{'name': 'base', 'mesh': 0}], 'meshes': gm,
         'buffers': [{'byteLength': len(blob)}], 'bufferViews': views, 'accessors': acc}
    return g, blob

def glb(g, blob):
    j = json.dumps(g, separators=(',', ':')).encode(); j += b' ' * (-len(j) % 4)
    return struct.pack('<4sII', b'glTF', 2, 12 + 8 + len(j) + 8 + len(blob)) + struct.pack('<I4s', len(j), b'JSON') + j + struct.pack('<I4s', len(blob), b'BIN\0') + blob

def datauri(g, blob):
    g['buffers'][0]['uri'] = 'data:application/octet-stream;base64,' + base64.b64encode(blob).decode(); return g

def one(f): return box(0 + f, 0 + f, 10 + f, 8)

def models():
    """name -> (file name, bytes). Coordinates end in a binary fraction, so they are exact as 32 bit floats."""
    m = {}
    # b64: three nodes (translation, translation + rotation, matrix), two meshes, base64 buffer, scene extras,
    # and numbers spelled in ways that are awkward to parse
    f = 5 / 32
    q = (0.1, 0.2, 0.3); w = math.sqrt(1 - sum(c * c for c in q))
    c, s = math.cos(math.radians(30)), math.sin(math.radians(30))
    mat = [c, s, 0, 0, -s, c, 0, 0, 0, 0, 1, 0, 1.0e-1, -7.123456789012345, 2.5e0, 1]
    nodes = [{'name': 'base', 'mesh': 0, 'children': [1], 'translation': [1.1, -2.2, 3.3000000000000003]},
             {'name': 'arm', 'mesh': 1, 'children': [2], 'translation': [0.1, 7.3e0, -12.345678], 'rotation': [q[0], q[1], q[2], w], 'scale': [1, 1, 1]},
             {'name': 'tip', 'matrix': mat}]
    g, bl = build([[one(f)], [box(4 + f, 0 + f, 2 + f, 2)]], 'b64', nodes, {'midpos': [0.1, 10.7, 0.30000000000000004], 'radius': 17.25, 'height': 2.34e1})
    t = json.dumps(datauri(g, bl), indent=1)
    for a, b in (('7.3,', '7.3e0,'), ('23.4', '2.34e+1'), ('2.5,', '0.25E1,'), ('-12.345678', '-12.34567800000000000000000000000000001'), ('17.25', '1725e-2'), ('10.7,', '10.70,')):
        assert t.count(a) == 1, (a, t.count(a)); t = t.replace(a, b)
    assert json.loads(t) == g
    m['b64'] = ('b64.gltf', t.encode())
    f = 1 / 16
    g, bl = build([[join([box(-12 - f, 0 + f, 12 + f, 8), box(12 + f, 0 + f, 6 + f, 4)])]], 'twobox'); m['twobox'] = ('twobox.glb', glb(g, bl))
    g, bl = build([[one(1 / 8)]], 'onebox'); m['onebox'] = ('onebox.glb', glb(g, bl))
    g, bl = build([[one(7 / 32)]], 'noasset'); del g['asset']; m['noasset'] = ('noasset.gltf', json.dumps(datauri(g, bl), indent=1).encode())
    g, bl = build([[one(9 / 32)]], 'noidx', index=None); m['noidx'] = ('noidx.glb', glb(g, bl))
    g, bl = build([[one(11 / 32)]], 'idx8', index='B'); m['idx8'] = ('idx8.glb', glb(g, bl))
    g, bl = build([[one(13 / 32)]], 'idx32', index='I'); m['idx32'] = ('idx32.glb', glb(g, bl))
    nodes = [{'name': 'base', 'mesh': 0, 'children': [1], 'scale': [1.5, 0.5, 2]},
             {'name': 'arm', 'mesh': 1, 'translation': [3.25, 1.5, -2.75], 'rotation': [0, 0, math.sin(math.radians(20)), math.cos(math.radians(20))], 'scale': [0.75, 1.25, 1]}]
    g, bl = build([[one(15 / 32)], [box(4 + 15 / 32, 15 / 32, 2 + 15 / 32, 2)]], 'scaled', nodes); m['scaled'] = ('scaled.glb', glb(g, bl))
    g, bl = build([[one(17 / 32)]], 'attrs', attrs=True); m['attrs'] = ('attrs.glb', glb(g, bl))
    return m

VARIANTS = {'main': ['b64', 'twobox', 'onebox'], 'noasset': ['noasset', 'onebox'],
            'noidx': ['noidx', 'onebox'], 'idx8': ['idx8', 'onebox'], 'idx32': ['idx32', 'onebox'],
            'scaled': ['scaled', 'onebox'], 'attrs': ['attrs', 'onebox']}

UNIT = '''return { NAME = {
  name = [[glTF test NAME]], description = [[test]], objectName = [[FILE]],
  footprintX = 3, footprintZ = 3, health = 700, metalCost = 100, energyCost = 100, buildTime = 100,
  maxSlope = 18, sightDistance = 273, category = [[LAND]],MOBILE
} }
'''
MOBILE = '''
  canMove = true, movementClass = [[tank3]], speed = 60, acceleration = 0.5, brakeRate = 0.5, turnRate = 600,'''
STATIC = '''
  yardMap = [[ooo ooo ooo]],'''

RULES = r'''-- Test only: puts the glTF test units on the map and prints what the simulation knows of their models.
local S = Spring
local NAMES = {--NAMES--}
local MOVERS = --MOVERS--
local function num(v) return string.format('%.9g', v) end
local function flat(v)
	if type(v) == 'number' then return num(v) end
	if type(v) ~= 'table' then return tostring(v) end
	local keys = {} for k in pairs(v) do keys[#keys + 1] = k end
	table.sort(keys, function(a, b) return tostring(a) < tostring(b) end)
	local o = {} for _, k in ipairs(keys) do o[#o + 1] = tostring(k) .. '=' .. flat(v[k]) end
	return '{' .. table.concat(o, ' ') .. '}'
end
local function describe(n, u)
	local list = S.GetUnitPieceList(u)
	S.Echo('SJ sim ' .. n .. ' pieces=' .. #list .. ' radius=' .. num(S.GetUnitRadius(u)) .. ' height=' .. num(S.GetUnitHeight(u)) .. ' collision=' .. flat({S.GetUnitCollisionVolumeData(u)}))
	for p, name in ipairs(list) do
		S.Echo('SJ sim ' .. n .. ' piece ' .. p .. ' ' .. name .. ' info=' .. flat(S.GetUnitPieceInfo(u, p)))
		S.Echo('SJ sim ' .. n .. ' piece ' .. p .. ' ' .. name .. ' matrix=' .. flat({S.GetUnitPieceMatrix(u, p)}) .. ' posdir=' .. flat({S.GetUnitPiecePosDir(u, p)}))
	end
end
function GameFrame(f)
	if f == 30 then
		for i, n in ipairs(NAMES) do
			local x, z = 400 + i * 200, 600
			local u = S.CreateUnit(n, x, S.GetGroundHeight(x, z), z, 0, 0)
			if not u then S.Echo('SJ sim ' .. n .. ' CREATE FAILED') else describe(n, u) end
		end
		-- two groups that drive through each other and through the buildings
		for i = 1, MOVERS do
			local t = i % 2
			local n = NAMES[i % #NAMES + 1] .. 'm'
			local x, z = 500 + (i % 6) * 70, (t == 0 and 250 or 1000) + math.floor(i / 6) * 70
			local u = S.CreateUnit(n, x, S.GetGroundHeight(x, z), z, 0, t)
			if not u then S.Echo('SJ sim ' .. n .. ' CREATE FAILED') else
				S.GiveOrderToUnit(u, CMD.MOVE, {x + 150, 0, 1250 - z}, 0)
				S.GiveOrderToUnit(u, CMD.MOVE, {1700 - x, 0, 1250 - z}, CMD.OPT_SHIFT)
				S.GiveOrderToUnit(u, CMD.MOVE, {x, 0, z}, CMD.OPT_SHIFT)
			end
		end
	end
	if f >= 30 and f % 30 == 0 then
		local all = S.GetAllUnits()
		local o = {}
		for i = 1, #all do
			local x, y, z = S.GetUnitPosition(all[i])
			local vx, vy, vz = S.GetUnitVelocity(all[i])
			o[#o + 1] = num(x) .. ',' .. num(y) .. ',' .. num(z) .. ',' .. num(vx) .. ',' .. num(vz) .. ',' .. tostring(S.GetUnitHeading(all[i]))
		end
		S.Echo('SJ state f=' .. f .. ' n=' .. #all .. ' ' .. table.concat(o, ' '))
	end
end
if Script and Script.UpdateCallIn then pcall(Script.UpdateCallIn, 'GameFrame') end
'''

DRAW = r'''-- Test only: prints the sync checksum and ends the run.
local S = Spring
local END = --END--
function GameFrame(f)
	if f == 1 then S.SendCommands('setminspeed 50', 'setmaxspeed 50') end
	if f % 30 == 0 then S.Echo('SJ sum f=' .. f .. ' ' .. tostring(S.GetPrevFrameSyncChecksum and S.GetPrevFrameSyncChecksum())) end
	if f == END then S.Echo('SJ END frame=' .. f) S.SendCommands('quitforce') end
end
local t0 = os.clock()
function Update()
	-- should the game wait for a start signal, give it
	if S.GetGameFrame() <= 0 and os.clock() - t0 > 3 then t0 = os.clock() S.SendCommands('forcestart') end
end
if Script and Script.UpdateCallIn then pcall(Script.UpdateCallIn, 'GameFrame') pcall(Script.UpdateCallIn, 'Update') end
'''

SCRIPT = '''[GAME]
{
 GameType=glTF test 1; MapName=blank; InitBlank=1;
 IsHost=1; HostIP=127.0.0.1; HostPort=8458; MyPlayerName=Tester;
 FixedRNGSeed=20261226; StartPosType=0; NumPlayers=1; NumTeams=2; NumAllyTeams=2;
 [MAPOPTIONS] { blank_map_x=4; blank_map_y=4; blank_map_height=100; }
 [MODOPTIONS] { MaxSpeed=50; MinSpeed=50; }
 [PLAYER0] { Name=Tester; Spectator=0; Team=0; }
 [TEAM0] { TeamLeader=0; AllyTeam=0; RGBColor=0.15 0.4 1; }
 [TEAM1] { TeamLeader=0; AllyTeam=1; RGBColor=1 0.2 0.1; }
 [ALLYTEAM0] { NumAllies=0; }
 [ALLYTEAM1] { NumAllies=0; }
}
'''

def main():
    out = Path(sys.argv[1]); var = sys.argv[2]; names = VARIANTS[var]
    game = out / 'games' / 'gltftest.sdd'
    for d in ('units', 'objects3d', 'LuaRules', 'gamedata'): (game / d).mkdir(parents=True, exist_ok=True)
    (game / 'modinfo.lua').write_text("return { name = 'glTF test', shortName = 'GT', description = 'test only', version = '1', modtype = 1 }\n")
    (game / 'gamedata' / 'movedefs.lua').write_text("return { { name = 'tank3', footprintX = 3, footprintZ = 3, maxSlope = 36, crushStrength = 50, maxWaterDepth = 20, dont_remove = true } }\n")
    mod = models()
    for n in names:
        fn, data = mod[n]
        (game / 'objects3d' / fn).write_bytes(data)
        for suffix, more in (('', STATIC), ('m', MOBILE)):
            (game / 'units' / ('gt%s%s.lua' % (n, suffix))).write_text(UNIT.replace('NAME', 'gt' + n + suffix).replace('FILE', fn).replace('MOBILE', more))
    main_run = var == 'main'
    (game / 'LuaRules' / 'main.lua').write_text(RULES.replace('--NAMES--', ','.join("'gt%s'" % n for n in names)).replace('--MOVERS--', '24' if main_run else '0'))
    (game / 'LuaRules' / 'draw.lua').write_text(DRAW.replace('--END--', '1800' if main_run else '240'))
    (out / 'script.txt').write_text(SCRIPT)
    (out / 'springsettings.cfg').write_text('LogFlushLevel=0\n')
    for p in sorted(game.rglob('*')):
        if p.is_file(): print(p.relative_to(out), p.stat().st_size)

if __name__ == '__main__': main()
