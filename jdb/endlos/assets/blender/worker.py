# worker.py - the endlos worker: one skinned mesh with vertex colours, the
# four tools as meshes on the "tool" bone, and eight clips.
#   blender -b --factory-startup --python worker.py -- out.glb regions.json
# The skeleton is EKMODEL's: same bone names, parents, rest places and rest
# turns (identity), so EKWALK's procedural pose and arm IK drive it as they
# drive the code-built worker. Each vertex carries in its texture
# coordinates its colour region (u) and its tone (v, AO and paint, / 1.5),
# so a loader can recolour it by a palette.
import sys, os, math, json
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ek_bl import *
import ek_bl

ARGS = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
OUT = ARGS[0] if ARGS else "worker.glb"
REGIONS_OUT = ARGS[1] if len(ARGS) > 1 else None

# --------------------------------------------------------------- skeleton
# name, parent, rest place in Blender coordinates (glTF x, -z, y)
BONES = [
    ("root", None, (0, 0, 0)), ("hips", "root", (0, 0, 0.95)), ("spine", "hips", (0, 0, 1.06)),
    ("head", "spine", (0, 0, 1.47)),
    ("arm_l", "spine", (-0.235, 0, 1.39)), ("fore_l", "arm_l", (-0.24, 0, 1.12)), ("hand_l", "fore_l", (-0.24, 0, 0.88)),
    ("arm_r", "spine", (0.235, 0, 1.39)), ("fore_r", "arm_r", (0.24, 0, 1.12)), ("hand_r", "fore_r", (0.24, 0, 0.88)),
    ("tool", "hand_r", (0.24, 0.02, 0.83)),
    ("thigh_l", "hips", (-0.1, 0, 0.92)), ("shin_l", "thigh_l", (-0.105, 0, 0.5)), ("foot_l", "shin_l", (-0.105, 0, 0.1)),
    ("thigh_r", "hips", (0.1, 0, 0.92)), ("shin_r", "thigh_r", (0.105, 0, 0.5)), ("foot_r", "shin_r", (0.105, 0, 0.1)),
    ("pack", "spine", (0, -0.17, 1.2)),
]
TB = V(BONES[10][2])

# --------------------------------------------------------------- palette
# palette keys are EKMODEL's (look.worker overrides them); "" is a fixed colour
PAL = {"skin": (240, 190, 150), "hair": (96, 62, 40), "helmet": (255, 196, 32), "shirt": (64, 104, 176),
       "vest": (255, 132, 28), "trousers": (52, 64, 92), "glove": (226, 190, 120), "boot": (92, 62, 42),
       "accent": (242, 168, 34), "wood": (176, 126, 78)}
REGIONS = [
    # name, palette key, multiplier, fixed colour
    ("skin", "skin", (1, 1, 1), None), ("nose", "skin", (1.0, 0.9, 0.88), None), ("ear_in", "skin", (0.86, 0.8, 0.78), None),
    ("hair", "hair", (1, 1, 1), None), ("helmet", "helmet", (1, 1, 1), None), ("helmet_rib", "helmet", (1.04, 1.04, 1.04), None),
    ("helmet_in", "", None, (58, 60, 66)), ("shirt", "shirt", (1, 1, 1), None), ("shirt_dark", "shirt", (0.84, 0.86, 0.9), None),
    ("undershirt", "", None, (240, 240, 234)), ("button", "", None, (236, 232, 220)), ("vest", "vest", (1, 1, 1), None),
    ("reflect", "", None, (214, 222, 230)), ("trim", "", None, (66, 66, 74)), ("trousers", "trousers", (1, 1, 1), None),
    ("trousers_dark", "trousers", (0.84, 0.84, 0.86), None), ("belt", "", None, (84, 56, 38)), ("metal", "", None, (206, 210, 216)),
    ("glove", "glove", (1, 1, 1), None), ("glove_dark", "glove", (0.8, 0.78, 0.76), None), ("boot", "boot", (1, 1, 1), None),
    ("boot_dark", "boot", (0.76, 0.74, 0.74), None), ("sole", "", None, (44, 38, 36)), ("lace", "", None, (232, 216, 172)),
    ("eye_white", "", None, (250, 250, 247)), ("iris", "", None, (78, 50, 34)), ("pupil", "", None, (22, 18, 20)),
    ("mouth", "", None, (134, 58, 58)), ("pack", "", None, (198, 172, 122)), ("pack_dark", "", None, (164, 138, 96)),
    ("strap", "", None, (98, 76, 52)), ("cord", "", None, (70, 52, 36)), ("accent", "accent", (1, 1, 1), None),
    ("white", "", None, (250, 250, 248)), ("lash", "", None, (40, 30, 30)),
    ("wood", "wood", (1, 1, 1), None), ("grip", "", None, (44, 52, 60)), ("bristle", "", None, (236, 206, 120)),
    ("steel", "", None, (150, 160, 174)), ("rubber", "", None, (40, 40, 46)), ("tube", "", None, (186, 194, 204)),
    ("red", "", None, (220, 50, 40)), ("cyan", "", None, (56, 196, 200)), ("brush_white", "", None, (236, 244, 250)),
    ("broom_head", "", None, (150, 96, 56)), ("nozzle", "", None, (58, 62, 70)),
]
RID = {r[0]: i for i, r in enumerate(REGIONS)}
TONE_SCALE = 1.5


def region_rgb(name):
    r = REGIONS[RID[name]]
    if r[1] == "":
        return r[3]
    base = PAL[r[1]]
    return tuple(base[k] * r[2][k] for k in range(3))


# --------------------------------------------------------------- weights

def w_one(b):
    return lambda p: {b: 1.0}


def w_torso(p):
    s = smoothstep(0.99, 1.13, p.z)
    w = {"hips": 1 - s, "spine": s}
    ax = abs(p.x)
    if p.z > 1.27 and ax > 0.15:
        k = smoothstep(0.15, 0.23, ax) * smoothstep(1.27, 1.36, p.z) * 0.6
        side = "arm_r" if p.x > 0 else "arm_l"
        w = {kk: vv * (1 - k) for kk, vv in w.items()}
        w[side] = w.get(side, 0) + k
    return w


def w_pelvis(p):
    w = w_torso(p)
    ax = abs(p.x)
    k = (1 - smoothstep(0.83, 0.95, p.z)) * smoothstep(0.03, 0.09, ax)
    if k > 0:
        side = "thigh_r" if p.x > 0 else "thigh_l"
        w = {kk: vv * (1 - k) for kk, vv in w.items()}
        w[side] = w.get(side, 0) + k
    return w


def w_head(p):
    s = smoothstep(1.44, 1.53, p.z)
    return {"spine": 1 - s, "head": s}


def w_arm(side):
    sfx = "_r" if side > 0 else "_l"

    def f(p):
        hand = 1 - smoothstep(0.865, 0.925, p.z)
        upper = smoothstep(1.075, 1.165, p.z)
        fore = max(0.0, 1 - hand - upper)
        w = {"hand" + sfx: hand, "fore" + sfx: fore, "arm" + sfx: upper}
        sp = smoothstep(1.36, 1.47, p.z) * 0.55 + smoothstep(0.24, 0.15, abs(p.x)) * smoothstep(1.3, 1.4, p.z) * 0.4
        if sp > 0:
            w = {kk: vv * (1 - sp) for kk, vv in w.items()}
            w["spine"] = sp
        return w
    return f


def w_hand(side):
    sfx = "_r" if side > 0 else "_l"

    def f(p):
        k = smoothstep(0.9, 0.95, p.z)
        return {"hand" + sfx: 1 - k, "fore" + sfx: k}
    return f


def w_leg(side):
    sfx = "_r" if side > 0 else "_l"

    def f(p):
        foot = 1 - smoothstep(0.12, 0.21, p.z)
        thigh = smoothstep(0.44, 0.56, p.z)
        shin = max(0.0, 1 - foot - thigh)
        w = {"foot" + sfx: foot, "shin" + sfx: shin, "thigh" + sfx: thigh}
        hk = smoothstep(0.86, 0.97, p.z)
        if hk > 0:
            w = {kk: vv * (1 - hk) for kk, vv in w.items()}
            w["hips"] = hk
        return w
    return f


def w_boot(side):
    sfx = "_r" if side > 0 else "_l"

    def f(p):
        k = smoothstep(0.13, 0.22, p.z)
        return {"foot" + sfx: 1 - k, "shin" + sfx: k}
    return f


# --------------------------------------------------------------- body shapes
# torso cross-sections: z, half width, half depth, forward offset, superellipse power
TORSO = [(0.78, 0.130, 0.100, -0.004, 2.4), (0.84, 0.160, 0.116, -0.008, 2.4), (0.92, 0.172, 0.122, -0.006, 2.5),
         (1.00, 0.170, 0.120, 0.002, 2.5), (1.10, 0.176, 0.124, 0.012, 2.6), (1.20, 0.190, 0.126, 0.016, 2.7),
         (1.29, 0.202, 0.122, 0.012, 2.8), (1.355, 0.200, 0.112, 0.004, 2.6), (1.405, 0.172, 0.098, -0.002, 2.4),
         (1.44, 0.118, 0.078, -0.006, 2.2), (1.47, 0.064, 0.058, -0.004, 2.0)]


def T(z, a, d=0.0):
    A, B, yo, p = interp_profile(TORSO, z)
    x, y = superellipse(a, A + d, B + d, p)
    return V((x, y + yo, z))


def torso_rows(zs, n, d, a0=0.0):
    return [[T(z, a0 + 2 * math.pi * i / n, d) for i in range(n)] for z in zs]


def vest_top(adeg):
    prof = [(0, 1.30), (22, 1.32), (40, 1.40), (55, 1.445), (66, 1.40), (78, 1.30), (90, 1.245), (102, 1.30),
            (114, 1.40), (125, 1.445), (140, 1.40), (158, 1.32), (180, 1.30), (202, 1.32), (220, 1.40), (236, 1.445),
            (252, 1.44), (270, 1.436), (288, 1.44), (304, 1.445), (320, 1.40), (338, 1.32), (360, 1.30)]
    a = adeg % 360
    for i in range(len(prof) - 1):
        if prof[i][0] <= a <= prof[i + 1][0]:
            t = (a - prof[i][0]) / (prof[i + 1][0] - prof[i][0])
            t = t * t * (3 - 2 * t)
            return lerp(prof[i][1], prof[i + 1][1], t)
    return 1.30


VEST_BOT = 0.962
VEST_IN, VEST_OUT = 0.006, 0.019


def vest_point(v, adeg, d):
    zt = vest_top(adeg)
    return T(VEST_BOT + (zt - VEST_BOT) * v, math.radians(adeg), d)


def catmull(pts, sub):
    out = []
    n = len(pts)
    for i in range(n - 1):
        p0 = pts[max(i - 1, 0)]
        p1, p2 = pts[i], pts[i + 1]
        p3 = pts[min(i + 2, n - 1)]
        for k in range(sub):
            t = k / sub
            t2, t3 = t * t, t * t * t
            out.append(0.5 * ((2 * p1) + (-p0 + p2) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t2 + (-p0 + 3 * p1 - 3 * p2 + p3) * t3))
    out.append(pts[-1])
    return out


def bvh_of(cages):
    bm = bmesh.new()
    for cg in cages:
        me = bpy.data.meshes.new("t")
        cg.bm.to_mesh(me)
        bm.from_mesh(me)
        bpy.data.meshes.remove(me)
    bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
    bvh = BVHTree.FromBMesh(bm)
    bm.free()
    return bvh


def project(bvh, pts, off):
    out = []
    for p in pts:
        loc, nrm, idx, dist = bvh.find_nearest(p)
        out.append(loc + nrm * off)
    return out


def torus(center, R, r, n_ring=24, n_tube=8, sx=1.0, sy=1.0):
    rows = []
    for j in range(n_tube):
        b = 2 * math.pi * j / n_tube
        rr = R + r * math.cos(b)
        z = center.z + r * math.sin(b)
        rows.append([V((center.x + rr * math.cos(2 * math.pi * i / n_ring) * sx,
                        center.y + rr * math.sin(2 * math.pi * i / n_ring) * sy, z)) for i in range(n_ring)])
    rows.append([p.copy() for p in rows[0]])
    cg = Cage()
    cg.grid(rows, closed_u=True)
    return cg


def oriented_box(center, size, rot, segs=(1, 1, 1), shape=None):
    cg = rounded_box(V((0, 0, 0)), size, segs, shape)
    for v in cg.bm.verts:
        v.co = rot @ v.co + center
    return cg


def flat_strip(path, width, thick, n=6):
    """A flat band along a path, its width across the surface (path given on the
    surface with normals implied by the path's neighbourhood)."""
    return tube_path(path, [width] * len(path), n, p=4.0, squash=thick / width, ref=V((0, 0, 1)))


def body_parts():
    P = []
    # ---- torso: the shirt, closed at the neck
    zs = [0.94, 1.0, 1.06, 1.12, 1.18, 1.24, 1.29, 1.33, 1.365, 1.395, 1.42, 1.44, 1.455, 1.47]
    shirt = Cage()
    shirt.grid(torso_rows(zs, 40, 0.0), closed_u=True, cap0=True, cap1=True)
    P.append(Part(shirt, RID["shirt"], w_torso, 0, "shirt"))
    # ---- pelvis in trousers
    pel = Cage()
    pel.grid(torso_rows([0.78, 0.82, 0.86, 0.9, 0.94, 0.98, 1.01], 40, 0.006), closed_u=True, cap0=True, cap1=True)
    P.append(Part(pel, RID["trousers"], w_pelvis, 0, "pelvis"))
    # ---- vest: a slab between two offsets of the torso, its top cut by vest_top
    na, nv = 72, 6
    outer = [[vest_point(j / (nv - 1), 360.0 * i / na, VEST_OUT) for i in range(na)] for j in range(nv)]
    inner = [[vest_point(j / (nv - 1), 360.0 * i / na, VEST_IN) for i in range(na)] for j in range(nv)]
    vest = Cage()
    vest.slab(outer, inner, closed_u=True)
    P.append(Part(vest, RID["vest"], w_torso, 0, "vest"))
    vest_bvh = bvh_of([vest])
    # piping along the vest's top edge and its hem
    edge = [vest_point(1.0, 360.0 * i / 72, (VEST_IN + VEST_OUT) / 2) for i in range(73)]
    P.append(Part(tube_path(edge, [0.0068] * len(edge), 6), RID["trim"], w_torso, 0, "vest_edge"))
    hem = [T(VEST_BOT, 2 * math.pi * i / 64, (VEST_IN + VEST_OUT) / 2) for i in range(65)]
    P.append(Part(tube_path(hem, [0.0072] * len(hem), 6), RID["trim"], w_torso, 0, "vest_hem"))
    # zip at the front
    zp = [T(z, math.pi / 2, VEST_OUT + 0.001) for z in [VEST_BOT + 0.005, 1.05, 1.15, 1.25]]
    P.append(Part(tube_path(zp, [0.0045] * 4, 6, p=3.0), RID["trim"], w_torso, 0, "zip"))
    # reflective bands: two rings and a band over each shoulder
    for zc in (1.030, 1.128):
        h = 0.0165
        o = [[T(z, 2 * math.pi * i / 40, VEST_OUT + 0.004) for i in range(40)] for z in (zc - h, zc + h)]
        n_ = [[T(z, 2 * math.pi * i / 40, VEST_OUT - 0.004) for i in range(40)] for z in (zc - h, zc + h)]
        band = Cage()
        band.slab(o, n_, closed_u=True)
        P.append(Part(band, RID["reflect"], w_torso, 0, "band"))
    for s in (-1, 1):
        ctrl = [T(1.12, math.radians(90 - s * 28), VEST_OUT), T(1.27, math.radians(90 - s * 30), VEST_OUT),
                T(1.385, math.radians(90 - s * 34), VEST_OUT), V((s * 0.118, 0.035, 1.47)), V((s * 0.125, -0.03, 1.47)),
                T(1.39, math.radians(270 + s * 34), VEST_OUT), T(1.27, math.radians(270 + s * 30), VEST_OUT),
                T(1.12, math.radians(270 + s * 28), VEST_OUT)]
        path = catmull(ctrl, 3)
        strap_path = project(vest_bvh, path, 0.0)
        P.append(Part(flat_strip(strap_path, 0.034, 0.012, 4), RID["vest"], w_torso, 0, "vest_strap"))
        stripe_path = project(vest_bvh, path, 0.006)
        P.append(Part(flat_strip(stripe_path, 0.019, 0.006, 4), RID["reflect"], w_torso, 0, "stripe"))
    # ---- collar, undershirt, buttons
    col = lathe([(0.066, 1.438), (0.072, 1.455), (0.07, 1.49), (0.062, 1.494), (0.058, 1.456)], 24,
                center=V((0, -0.004, 0)), cap0=False, cap1=False)
    P.append(Part(col, RID["shirt"], w_head, 0, "collar"))
    for s in (-1, 1):
        cp = catmull([V((s * 0.058, 0.03, 1.487)), V((s * 0.052, 0.072, 1.462)), V((s * 0.034, 0.1, 1.42))], 3)
        P.append(Part(tube_path(cp, [0.02, 0.022, 0.024, 0.024, 0.02, 0.016, 0.012][:len(cp)] + [0.012] * max(0, len(cp) - 7), 8, p=3.5, squash=0.28, ref=V((0, 1, 0.6)).normalized()), RID["shirt_dark"], w_torso, 0, "collar_flap"))
    tee = T(1.425, math.pi / 2, 0.002)
    P.append(Part(oriented_box(tee, (0.05, 0.006, 0.036), Matrix.Rotation(math.radians(40), 3, "X")), RID["undershirt"], w_torso, 1, "tee"))
    for z in (1.36, 1.3):
        bp = T(z, math.pi / 2, 0.003)
        P.append(Part(ellipsoid(bp, (0.008, 0.004, 0.008), 8, 4), RID["button"], w_torso, 0, "button"))
    # ---- belt and buckle
    bo = [[T(z, 2 * math.pi * i / 64, 0.017) for i in range(64)] for z in (0.925, 0.962)]
    bi = [[T(z, 2 * math.pi * i / 64, 0.005) for i in range(64)] for z in (0.925, 0.962)]
    belt = Cage()
    belt.slab(bo, bi, closed_u=True)
    P.append(Part(belt, RID["belt"], w_pelvis, 0, "belt"))
    bk = T(0.9435, math.pi / 2, 0.02)
    P.append(Part(oriented_box(bk, (0.062, 0.012, 0.046), Matrix.Identity(3), (1, 1, 1)), RID["metal"], w_pelvis, 2, "buckle"))
    P.append(Part(oriented_box(bk + V((0, 0.005, 0)), (0.034, 0.008, 0.02), Matrix.Identity(3), (1, 1, 1)), RID["belt"], w_pelvis, 2, "buckle_in"))
    for adeg in (40, 140, 230, 310):
        lp = T(0.944, math.radians(adeg), 0.02)
        rot = Matrix.Rotation(math.radians(adeg - 90), 3, 'Z')
        P.append(Part(oriented_box(lp, (0.016, 0.008, 0.05), rot), RID["trousers"], w_pelvis, 1, "loop"))
    # ---- legs
    for s in (-1, 1):
        prof = [(0.88, 0.104, 0.106, 0.0), (0.8, 0.1, 0.102, 0.0), (0.7, 0.094, 0.096, 0.002), (0.6, 0.088, 0.09, 0.004),
                (0.52, 0.084, 0.088, 0.008), (0.45, 0.083, 0.086, 0.004), (0.36, 0.084, 0.086, 0.0), (0.27, 0.085, 0.087, 0.0),
                (0.2, 0.088, 0.09, 0.002), (0.155, 0.093, 0.095, 0.004), (0.125, 0.095, 0.097, 0.006)]
        rows = []
        for (z, rx, ry, yo) in prof:
            cx = s * (0.1 + 0.005 * smoothstep(0.92, 0.5, z))
            rows.append(ring_pts(V((cx, yo, z)), V((1, 0, 0)), V((0, 1, 0)), rx, ry, 20, 2.2))
        leg = Cage()
        leg.grid(rows, closed_u=True, cap0=True, cap1=True)
        P.append(Part(leg, RID["trousers"], w_leg(s), 0, "leg"))
        # hem
        hem = [[V((s * 0.105 + math.cos(2 * math.pi * i / 28) * r, 0.006 + math.sin(2 * math.pi * i / 28) * r * 1.02, z)) for i in range(28)]
               for (z, r) in ((0.12, 0.099), (0.165, 0.097))]
        hin = [[V((s * 0.105 + math.cos(2 * math.pi * i / 28) * r, 0.006 + math.sin(2 * math.pi * i / 28) * r * 1.02, z)) for i in range(28)]
               for (z, r) in ((0.12, 0.088), (0.165, 0.088))]
        hc = Cage()
        hc.slab(hem, hin, closed_u=True)
        P.append(Part(hc, RID["trousers_dark"], w_leg(s), 0, "hem"))
        # cargo pocket with its flap and button on the outer thigh
        side_x = s * (0.105 + 0.088)
        P.append(Part(oriented_box(V((side_x, 0.004, 0.615)), (0.034, 0.125, 0.15), Matrix.Identity(3), (1, 2, 2),
                                   lambda q: V((q.x * (0.7 if q.x * s < 0 else 1.0), q.y, q.z))), RID["trousers_dark"], w_leg(s), 1, "pocket"))
        P.append(Part(oriented_box(V((side_x + s * 0.012, 0.004, 0.69)), (0.03, 0.132, 0.045), Matrix.Identity(3), (1, 2, 1)),
                      RID["trousers"], w_leg(s), 1, "flap"))
        P.append(Part(ellipsoid(V((side_x + s * 0.028, 0.004, 0.682)), (0.005, 0.009, 0.009), 8, 4), RID["button"], w_leg(s), 0, "pbutton"))
        # back pocket
        bpp = T(0.87, math.radians(270 + s * 32), 0.006)
        P.append(Part(oriented_box(bpp + V((0, -0.006, 0)), (0.11, 0.018, 0.1), Matrix.Rotation(math.radians(s * 22), 3, 'Z')),
                      RID["trousers_dark"], w_pelvis, 2, "bpocket"))
        # knee seam
    # ---- boots
    for s in (-1, 1):
        cx = s * 0.105

        def boot_shape(q, s=s):
            # heel narrower, toe rounder and lower, sole flat
            y = q.y
            x = q.x * (0.86 + 0.2 * smoothstep(-0.5, 0.2, y) - 0.08 * smoothstep(0.3, 0.5, y))
            z = q.z
            if z > -0.2:
                z = z - 0.32 * smoothstep(0.05, 0.5, y) * (z + 0.2)
            if y < -0.4 and z > 0:
                z = z + 0.05
            return V((x + s * 0.03 * smoothstep(0.0, 0.5, y), y, z))
        P.append(Part(rounded_box(V((cx, 0.045, 0.08)), (0.13, 0.29, 0.13), (2, 4, 2), boot_shape), RID["boot"], w_boot(s), 1, "boot"))
        P.append(Part(tube_path([V((cx, -0.004, 0.07)), V((cx, -0.002, 0.14)), V((cx, 0.0, 0.215))], [0.068, 0.07, 0.072], 16),
                      RID["boot"], w_boot(s), 1, "shaft"))
        P.append(Part(torus(V((cx, 0.0, 0.215)), 0.071, 0.013, 16, 6), RID["boot_dark"], w_boot(s), 0, "collar"))
        P.append(Part(rounded_box(V((cx + s * 0.006, 0.152, 0.052)), (0.122, 0.09, 0.082), (2, 2, 2),
                                  lambda q: V((q.x * (1 - 0.25 * smoothstep(0.0, 0.5, q.y)), q.y, q.z - 0.3 * smoothstep(0.1, 0.5, q.y) * (q.z + 0.5)))),
                      RID["boot_dark"], w_boot(s), 1, "toecap"))
        sole = rounded_box(V((cx + s * 0.006, 0.045, 0.02)), (0.15, 0.325, 0.042), (2, 4, 1),
                           lambda q: V((q.x * (0.86 + 0.2 * smoothstep(-0.5, 0.2, q.y) - 0.1 * smoothstep(0.3, 0.5, q.y)), q.y, q.z)))
        for e in sole.bm.edges:
            e[sole.crease] = 0.55
        P.append(Part(sole, RID["sole"], w_boot(s), 1, "sole"))
        # tongue and laces
        P.append(Part(oriented_box(V((cx, 0.07, 0.13)), (0.06, 0.03, 0.1), Matrix.Rotation(math.radians(-28), 3, 'X'), (1, 1, 2)),
                      RID["boot_dark"], w_boot(s), 1, "tongue"))
        for k in range(3):
            z = 0.105 + k * 0.03
            y = 0.098 - k * 0.016
            lp = [V((cx - 0.034, y - 0.008, z - 0.006)), V((cx, y + 0.004, z + 0.004)), V((cx + 0.034, y - 0.008, z + 0.014))]
            P.append(Part(tube_path(catmull(lp, 2), [0.0055] * 5, 4), RID["lace"], w_boot(s), 0, "lace"))
    # ---- arms: a short shirt sleeve from the shoulder seam, a turned-up cuff, skin
    for s in (-1, 1):
        sp = catmull([V((s * 0.165, -0.004, 1.405)), V((s * 0.205, -0.004, 1.392)), V((s * 0.229, -0.002, 1.34)),
                      V((s * 0.236, 0.0, 1.27)), V((s * 0.239, 0.001, 1.225))], 2)
        P.append(Part(tube_path(sp, [0.05, 0.056, 0.061, 0.063, 0.064, 0.065, 0.066, 0.067, 0.068][:len(sp)], 12),
                      RID["shirt"], w_arm(s), 1, "sleeve"))
        cuff = lathe([(0.061, 1.208), (0.071, 1.212), (0.074, 1.226), (0.073, 1.244), (0.068, 1.25), (0.061, 1.246)], 16,
                     center=V((s * 0.239, 0.001, 0)), cap0=False, cap1=False)
        P.append(Part(cuff, RID["shirt_dark"], w_arm(s), 0, "cuff_sleeve"))
    for s in (-1, 1):
        P.append(Part(tube_path([V((s * 0.234, 0.0, 1.3)), V((s * 0.237, 0.003, 1.2)), V((s * 0.24, 0.006, 1.12)),
                                 V((s * 0.241, 0.006, 1.02)), V((s * 0.242, 0.004, 0.93))], [0.05, 0.048, 0.046, 0.044, 0.038], 10),
                      RID["skin"], w_arm(s), 1, "arm"))
    # ---- gloves
    # right: a fist round the tool's grip (vertical through the tool bone)
    g = TB
    P.append(Part(rounded_box(g + V((0.02, -0.004, 0.012)), (0.062, 0.088, 0.1), (2, 2, 2)), RID["glove"], w_hand(1), 1, "fist"))
    P.append(Part(rounded_box(g + V((0.05, -0.004, 0.02)), (0.012, 0.07, 0.07), (1, 1, 1)), RID["glove_dark"], w_hand(1), 2, "knuckle"))
    for k, z in enumerate((0.044, 0.018, -0.008, -0.032)):
        r = 0.031
        pts = [g + V((math.cos(math.radians(a)) * r, math.sin(math.radians(a)) * r, z)) for a in (20, 60, 100, 140, 175, 205)]
        P.append(Part(tube_path(pts, [0.0155 - 0.001 * k] * 6, 6), RID["glove"], w_hand(1), 1, "finger"))
    th = [g + V((-0.025, -0.022, 0.05)), g + V((-0.034, 0.012, 0.062)), g + V((-0.018, 0.038, 0.06)), g + V((0.004, 0.044, 0.05))]
    P.append(Part(tube_path(catmull(th, 2), [0.019, 0.019, 0.018, 0.017, 0.016, 0.015, 0.014], 6), RID["glove"], w_hand(1), 1, "thumb"))
    P.append(Part(tube_path([V((0.243, -0.002, 0.872)), V((0.243, -0.002, 0.905)), V((0.243, -0.002, 0.945))], [0.05, 0.054, 0.059], 12),
                  RID["glove_dark"], w_hand(1), 1, "cuff"))
    # left: open and relaxed, palm toward the thigh
    hl = V((-0.248, 0.006, 0.83))
    P.append(Part(rounded_box(hl, (0.05, 0.088, 0.1), (2, 2, 2)), RID["glove"], w_hand(-1), 1, "palm"))
    P.append(Part(rounded_box(hl + V((-0.024, 0.0, 0.01)), (0.012, 0.07, 0.07), (1, 1, 1)), RID["glove_dark"], w_hand(-1), 2, "knuckle"))
    for k, y in enumerate((0.034, 0.012, -0.01, -0.031)):
        ln = 0.072 - 0.006 * abs(k - 1.2)
        pts = [hl + V((0.0, y, -0.04)), hl + V((0.006, y, -0.04 - ln * 0.55)), hl + V((0.024, y + 0.002, -0.04 - ln * 0.9)),
               hl + V((0.04, y + 0.004, -0.04 - ln * 0.95))]
        P.append(Part(tube_path(pts, [0.0155] * 4, 6), RID["glove"], w_hand(-1), 1, "finger"))
    th = [hl + V((0.018, 0.03, 0.02)), hl + V((0.03, 0.05, -0.01)), hl + V((0.034, 0.058, -0.045))]
    P.append(Part(tube_path(catmull(th, 2), [0.019, 0.018, 0.017, 0.016, 0.015], 6), RID["glove"], w_hand(-1), 1, "thumb"))
    P.append(Part(tube_path([V((-0.243, -0.002, 0.872)), V((-0.243, -0.002, 0.905)), V((-0.243, -0.002, 0.945))], [0.05, 0.054, 0.059], 12),
                  RID["glove_dark"], w_hand(-1), 1, "cuff"))
    return P


# head ------------------------------------------------------------------
HC = V((0, 0.012, 1.596))
HR = (0.142, 0.146, 0.156)


def skull_deform(p):
    x, y, z = p.x, p.y, p.z
    if z < 0:
        x *= 1 + 0.07 * (-z)
        y += 0.1 * (-z) * max(0.0, y)
    if y > 0:
        y *= 0.93
    y -= 0.05 * max(0.0, -y) * max(0.0, z + 0.4)
    return V((x, y, z))


def head_parts():
    P = []
    skull = ellipsoid(HC, HR, 24, 16, skull_deform)
    P.append(Part(skull, RID["skin"], w_head, 0, "skull"))
    face_bvh = bvh_of([ellipsoid(HC, HR, 28, 18, skull_deform)])

    def on_face(x, z, off):
        hit = face_bvh.ray_cast(V((x, 0.5, z)), V((0, -1, 0)), 1.0)
        return hit[0] + hit[1] * off, hit[1]
    P.append(Part(tube_path([HC + V((0, -0.01, -0.2)), HC + V((0, -0.008, -0.13)), HC + V((0, -0.004, -0.07))],
                            [0.06, 0.06, 0.07], 14), RID["skin"], w_head, 1, "neck"))
    # nose, ears
    np_, nn = on_face(0.0, 1.552, -0.004)
    P.append(Part(ellipsoid(np_ + V((0, 0.01, 0)), (0.019, 0.023, 0.025), 12, 8), RID["nose"], w_head, 0, "nose"))
    for s in (-1, 1):
        P.append(Part(ellipsoid(V((s * 0.142, -0.006, 1.598)), (0.02, 0.036, 0.046), 8, 6,
                                lambda q: V((q.x, q.y, q.z + 0.15 * q.y * q.y))), RID["skin"], w_head, 1, "ear"))
        P.append(Part(ellipsoid(V((s * 0.152, -0.002, 1.598)), (0.008, 0.02, 0.028), 8, 4), RID["ear_in"], w_head, 0, "ear_in"))
    # eyes: small and dark with a little white and a glint, a thin lid line;
    # soft arched brows, highest in their middle; a smile with lifted corners
    for s in (-1, 1):
        ex, ez = s * 0.054, 1.59
        ep, en = on_face(ex, ez, -0.008)
        P.append(Part(ellipsoid(ep, (0.022, 0.014, 0.027), 12, 8), RID["eye_white"], w_head, 0, "eye"))
        ip, _ = on_face(ex - s * 0.002, ez - 0.002, 0.004)
        P.append(Part(ellipsoid(ip, (0.016, 0.007, 0.02), 10, 6), RID["iris"], w_head, 0, "iris"))
        P.append(Part(ellipsoid(ip + V((0, 0.005, 0)), (0.009, 0.004, 0.011), 8, 4), RID["pupil"], w_head, 0, "pupil"))
        P.append(Part(ellipsoid(ip + V((s * 0.006, 0.009, 0.008)), (0.005, 0.003, 0.005), 8, 4), RID["white"], w_head, 0, "glint"))
        lash = [on_face(ex - 0.022, ez + 0.004, 0.006)[0], on_face(ex - 0.011, ez + 0.022, 0.007)[0], on_face(ex, ez + 0.027, 0.007)[0],
                on_face(ex + 0.011, ez + 0.023, 0.007)[0], on_face(ex + 0.022, ez + 0.007, 0.006)[0]]
        P.append(Part(tube_path(catmull(lash, 3), [0.0028, 0.0032, 0.0035, 0.0036, 0.0036, 0.0036, 0.0036, 0.0036, 0.0035, 0.0034, 0.0032, 0.003, 0.0028], 6),
                      RID["lash"], w_head, 0, "lash"))
        brow = [on_face(s * 0.086, 1.624, 0.006)[0], on_face(s * 0.068, 1.635, 0.007)[0], on_face(s * 0.044, 1.638, 0.007)[0],
                on_face(s * 0.024, 1.633, 0.006)[0]]
        P.append(Part(tube_path(catmull(brow, 3), [0.005, 0.0065, 0.0078, 0.0085, 0.0088, 0.0088, 0.0085, 0.0078, 0.0068, 0.0058], 6, p=2.6, squash=0.6),
                      RID["hair"], w_head, 0, "brow"))
    mouth = [on_face(-0.04, 1.514, 0.002)[0], on_face(-0.022, 1.503, 0.003)[0], on_face(0.0, 1.5, 0.003)[0],
             on_face(0.022, 1.503, 0.003)[0], on_face(0.04, 1.514, 0.002)[0]]
    P.append(Part(tube_path(catmull(mouth, 3), [0.0024, 0.003, 0.0035, 0.0038, 0.004, 0.0041, 0.0041, 0.004, 0.0038, 0.0035, 0.003, 0.0027, 0.0024], 6),
                  RID["mouth"], w_head, 0, "mouth"))
    for s in (-1, 1):
        dim = [on_face(s * 0.039, 1.521, 0.002)[0], on_face(s * 0.045, 1.515, 0.002)[0], on_face(s * 0.044, 1.507, 0.002)[0]]
        P.append(Part(tube_path(catmull(dim, 2), [0.0016, 0.002, 0.0022, 0.002, 0.0016], 6), RID["mouth"], w_head, 0, "dimple"))
    # hair: a cap round the back of the head below the helmet, sideburns
    def hair_pt(adeg, z, scale):
        t = (z - HC.z) / HR[2]
        t = max(-0.999, min(0.999, t))
        th = math.acos(-t)
        a = math.radians(adeg)
        q = skull_deform(V((math.sin(th) * math.cos(a), math.sin(th) * math.sin(a), -math.cos(th))))
        return V((HC.x + q.x * HR[0] * scale, HC.y + q.y * HR[1] * scale, HC.z + q.z * HR[2]))
    ang = [195 + 150 * i / 24 for i in range(25)]
    zs = [1.535, 1.56, 1.6, 1.64, 1.68, 1.71]
    lift = lambda adeg, z: 1.0 + 0.012 * math.sin(adeg * 0.7) * (1 - smoothstep(1.6, 1.71, z))
    outer = [[hair_pt(a, z, 1.06 * lift(a, z)) for a in ang] for z in zs]
    inner = [[hair_pt(a, z, 0.99) for a in ang] for z in zs]
    hair = Cage()
    hair.slab(outer, inner)
    P.append(Part(hair, RID["hair"], w_head, 0, "hair"))
    for s in (-1, 1):
        P.append(Part(ellipsoid(V((s * 0.134, 0.03, 1.612)), (0.014, 0.024, 0.046), 8, 4), RID["hair"], w_head, 0, "sideburn"))
    # ---- hard hat: dome, brim, ribs, inner band, badge
    dome_prof = [(0.17, 1.655), (0.169, 1.69), (0.161, 1.725), (0.143, 1.765), (0.11, 1.797), (0.062, 1.816), (0.02, 1.822)]
    dome = lathe(dome_prof, 24, scale_xy=(1.0, 1.1), center=V((0, 0.006, 0)), cap0=True, cap1=True)
    P.append(Part(dome, RID["helmet"], w_head, 1, "dome"))

    def dome_r(z):
        return interp_profile([(zz, rr) for (rr, zz) in dome_prof], z)[0]

    def dome_pt(x_plane, z, back, off):
        r = dome_r(z) + off
        y = 1.1 * math.sqrt(max(r * r - x_plane * x_plane, 0.0))
        return V((x_plane, 0.006 + (-y if back else y), z))
    zr = [1.672, 1.7, 1.73, 1.76, 1.785, 1.805, 1.818]
    for xp, w in ((0.0, 0.017), (-0.062, 0.012), (0.062, 0.012)):
        path = [dome_pt(xp, z, False, 0.0) for z in zr] + [dome_pt(xp, z, True, 0.0) for z in reversed(zr)]
        if xp != 0.0:
            path = [p for p in path if dome_r(p.z) > abs(xp) + 0.02]
        path = catmull(path, 1)
        P.append(Part(tube_path(path, [w] * len(path), 6, p=3.0, squash=0.55, ref=V((1, 0, 0))), RID["helmet_rib"], w_head, 0, "rib"))
    # brim: a closed ring; wider in front (the peak), droops at its edge
    nb = 36
    rows = []
    prof = [(0.0, 0.006), (1.0, 0.004), (1.0, -0.006), (0.0, -0.008)]
    for (u, dz) in prof:
        ring = []
        for i in range(nb):
            a = 2 * math.pi * i / nb
            sa = math.sin(a)
            r_in, r_out = 0.162, 0.19 + 0.02 * max(0.0, sa) ** 2 + 0.008 * max(0.0, -sa)
            r = lerp(r_in, r_out, u)
            droop = -0.01 * u * (0.4 + 0.6 * max(0.0, sa))
            ring.append(V((math.cos(a) * r, 0.006 + sa * r * 1.06, 1.662 + dz + droop)))
        rows.append(ring)
    rows.append([p.copy() for p in rows[0]])
    brim = Cage()
    brim.grid(rows, closed_u=True)
    P.append(Part(brim, RID["helmet"], w_head, 1, "brim"))
    band = lathe([(0.152, 1.64), (0.158, 1.646), (0.158, 1.664), (0.152, 1.664)], 18, scale_xy=(1.0, 1.08), center=V((0, 0.006, 0)), cap0=True, cap1=True)
    P.append(Part(band, RID["helmet_in"], w_head, 0, "band"))
    bp = dome_pt(0.0, 1.735, False, 0.003)
    rot = Matrix.Rotation(math.radians(38), 3, "X")
    P.append(Part(oriented_box(bp, (0.072, 0.012, 0.05), rot), RID["white"], w_head, 1, "badge"))
    P.append(Part(oriented_box(bp + rot @ V((0, 0.006, 0)), (0.046, 0.006, 0.03), rot), RID["accent"], w_head, 1, "badge_in"))
    for s in (-1, 1):
        for k in range(2):
            a = math.radians(90 + s * (52 + k * 16))
            sp = V((math.cos(a) * 0.171, 0.006 + math.sin(a) * 0.171 * 1.1, 1.684))
            P.append(Part(oriented_box(sp, (0.022, 0.012, 0.016), Matrix.Rotation(a - math.pi / 2, 3, 'Z')), RID["helmet_rib"], w_head, 1, "slot"))
    return P


def pack_parts():
    P = []
    c = V((0, -0.232, 1.175))

    def sack(q):
        x, y, z = q.x, q.y, q.z
        if z > 0:
            k = 1 - 0.55 * z * z
            x *= k
            y *= k
        if y > 0:
            y *= 0.55
        bump = 0.04 * math.sin(3.1 * x + 1.3) * math.sin(2.3 * z + 0.4)
        return V((x * (1 + bump), y, z * (1 + 0.5 * bump)))
    P.append(Part(ellipsoid(c, (0.13, 0.092, 0.155), 12, 8, sack), RID["pack"], w_one("pack"), 1, "sack"))
    P.append(Part(tube_path([c + V((0, 0.014, 0.12)), c + V((0, 0.014, 0.17)), c + V((0, 0.016, 0.2))], [0.035, 0.03, 0.044], 12),
                  RID["pack"], w_one("pack"), 1, "neck"))
    P.append(Part(torus(c + V((0, 0.014, 0.168)), 0.033, 0.0085, 16, 6), RID["cord"], w_one("pack"), 0, "tie"))
    P.append(Part(tube_path([c + V((0.02, 0.0, 0.168)), c + V((0.05, -0.04, 0.14)), c + V((0.06, -0.06, 0.1))], [0.006] * 3, 6),
                  RID["cord"], w_one("pack"), 0, "tie_end"))
    P.append(Part(oriented_box(c + V((0.035, -0.085, -0.03)), (0.075, 0.012, 0.065), Matrix.Rotation(math.radians(8), 3, 'Y')),
                  RID["pack_dark"], w_one("pack"), 2, "patch"))
    return P


def strap_part(vest_bvh):
    ctrl = [V((0.07, -0.21, 1.31)), V((0.115, -0.1, 1.44)), V((0.12, 0.0, 1.475)), V((0.09, 0.11, 1.4)),
            V((0.02, 0.15, 1.25)), V((-0.08, 0.14, 1.1)), V((-0.17, 0.08, 0.99)), V((-0.2, -0.04, 0.99)), V((-0.11, -0.2, 1.06))]
    path = project(vest_bvh, catmull(ctrl, 4), 0.01)
    return Part(flat_strip(path, 0.022, 0.009), RID["strap"], w_torso, 0, "strap")


# --------------------------------------------------------------- tools

def tool_parts(name):
    P = []
    t = TB
    one = w_one("tool")
    if name == "broom":
        P.append(Part(tube_path([t + V((0, 0, 0.31)), t + V((0, 0, 0.0)), t + V((0, 0, -1.07))], [0.019, 0.019, 0.019], 10), RID["wood"], one, 1, "handle"))
        P.append(Part(ellipsoid(t + V((0, 0, 0.31)), (0.021, 0.021, 0.016), 10, 6), RID["red"], one, 1, "cap"))
        P.append(Part(tube_path([t + V((0, 0, 0.1)), t + V((0, 0, 0.0)), t + V((0, 0, -0.1))], [0.024, 0.025, 0.024], 12), RID["grip"], one, 1, "grip"))
        for z in (0.075, -0.075):
            P.append(Part(torus(t + V((0, 0, z)), 0.024, 0.005, 14, 6), RID["grip"], one, 0, "ring"))
        P.append(Part(tube_path([t + V((0, 0, -0.98)), t + V((0, 0, -1.04)), t + V((0, 0, -1.08))], [0.023, 0.026, 0.03], 12), RID["steel"], one, 1, "ferrule"))
        for s in (-1, 1):
            P.append(Part(tube_path([t + V((0, 0, -1.02)), t + V((s * 0.13, 0, -1.08))], [0.0065, 0.0065], 6), RID["steel"], one, 0, "brace"))
        head = rounded_box(t + V((0, 0, -1.108)), (0.46, 0.085, 0.06), (4, 1, 1))
        for e in head.bm.edges:
            e[head.crease] = 0.4
        P.append(Part(head, RID["broom_head"], one, 2, "head"))
        P.append(Part(rounded_box(t + V((0, 0, -1.1)), (0.468, 0.09, 0.018), (4, 1, 1)), RID["accent"], one, 2, "stripe"))

        def tufts(q):
            x = q.x * (1 + 0.06 * (0.5 - q.z))
            y = q.y * (1 + 0.25 * (0.5 - q.z))
            z = q.z
            if z < -0.49:
                i = round((q.x + 0.5) * 22)
                z -= 0.0 if i % 2 == 0 else -0.16
            return V((x, y, z))
        P.append(Part(rounded_box(t + V((0, 0, -1.19)), (0.44, 0.072, 0.12), (22, 2, 2), tufts), RID["bristle"], one, 1, "bristles"))
    elif name == "vacuum":
        P.append(Part(tube_path([t + V((0, 0, 0.13)), t + V((0, 0, 0.0)), t + V((0, 0, -0.93))], [0.022, 0.022, 0.022], 12), RID["tube"], one, 1, "tube"))
        P.append(Part(tube_path([t + V((0, 0, 0.1)), t + V((0, 0, 0.0)), t + V((0, 0, -0.1))], [0.03, 0.031, 0.029], 14), RID["grip"], one, 1, "grip"))
        P.append(Part(rounded_box(t + V((0, 0.032, 0.03)), (0.016, 0.03, 0.05)), RID["red"], one, 2, "trigger"))
        hose = catmull([t + V((0, -0.01, 0.12)), t + V((0, -0.06, 0.22)), t + V((0, -0.16, 0.25)), t + V((0, -0.24, 0.18)), t + V((0, -0.26, 0.06))], 6)
        P.append(Part(tube_path(hose, [0.03 if k % 2 == 0 else 0.026 for k in range(len(hose))], 12), RID["rubber"], one, 0, "hose"))
        P.append(Part(tube_path([t + V((0, 0, -0.92)), t + V((0, 0.012, -0.955)), t + V((0, 0.03, -0.968))], [0.026, 0.028, 0.03], 12), RID["nozzle"], one, 1, "neck"))
        nz = rounded_box(t + V((0, 0.03, -0.975)), (0.38, 0.15, 0.05), (4, 2, 1))
        for e in nz.bm.edges:
            e[nz.crease] = 0.45
        P.append(Part(nz, RID["nozzle"], one, 2, "nozzle"))
        P.append(Part(rounded_box(t + V((0, 0.03, -0.949)), (0.33, 0.11, 0.012), (3, 1, 1)), RID["accent"], one, 2, "stripe"))
        P.append(Part(rounded_box(t + V((0, 0.104, -0.988)), (0.37, 0.014, 0.024), (3, 1, 1)), RID["rubber"], one, 2, "lip"))
        for s in (-1, 1):
            P.append(Part(tube_path([t + V((s * 0.17, -0.035, -0.984)), t + V((s * 0.195, -0.035, -0.984))], [0.016, 0.016], 12), RID["rubber"], one, 1, "wheel"))
    elif name == "shovel":
        P.append(Part(tube_path([t + V((0, 0, 0.1)), t + V((0, 0, 0.0)), t + V((0, 0, -0.62))], [0.019, 0.019, 0.02], 10), RID["wood"], one, 1, "shaft"))
        dg = catmull([t + V((-0.045, 0, 0.09)), t + V((-0.055, 0, 0.17)), t + V((0, 0, 0.21)), t + V((0.055, 0, 0.17)), t + V((0.045, 0, 0.09))], 3)
        P.append(Part(tube_path(dg, [0.012] * len(dg), 8), RID["grip"], one, 0, "dgrip"))
        P.append(Part(tube_path([t + V((0, 0, -0.58)), t + V((0, 0, -0.63)), t + V((0, 0, -0.665))], [0.022, 0.025, 0.03], 12), RID["steel"], one, 1, "socket"))

        def spade(q):
            x, y, z = q.x, q.y, q.z
            if z < 0:
                x *= 1 - 0.55 * (-2 * z) ** 1.6
            y += 0.6 * (x * x) * 4
            return V((x, y, z))
        bl = rounded_box(t + V((0, 0.012, -0.76)), (0.24, 0.012, 0.2), (4, 1, 4), spade)
        for e in bl.bm.edges:
            e[bl.crease] = 0.6
        P.append(Part(bl, RID["steel"], one, 2, "blade"))
        P.append(Part(rounded_box(t + V((0, 0.008, -0.665)), (0.23, 0.028, 0.02), (3, 1, 1)), RID["accent"], one, 2, "tread"))
    else:  # toothbrush
        path = [t + V((0, 0, 0.1)), t + V((0, 0, 0.0)), t + V((0, 0, -0.2)), t + V((0, -0.004, -0.34)), t + V((0, -0.01, -0.41))]
        P.append(Part(tube_path(catmull(path, 3), [0.022, 0.024, 0.026, 0.026, 0.024, 0.02, 0.016, 0.013, 0.012, 0.012, 0.012, 0.012, 0.013], 12, squash=0.72, ref=V((0, 1, 0))),
                      RID["brush_white"], one, 1, "handle"))
        P.append(Part(tube_path([t + V((0, 0, 0.07)), t + V((0, 0, 0.0)), t + V((0, 0, -0.09))], [0.027, 0.029, 0.027], 12, squash=0.78, ref=V((0, 1, 0))),
                      RID["cyan"], one, 1, "grip"))
        P.append(Part(rounded_box(t + V((0, -0.016, -0.466)), (0.058, 0.026, 0.13), (1, 1, 2)), RID["brush_white"], one, 2, "head"))
        for k in range(6):
            for j in range(3):
                x = -0.017 + j * 0.017
                z = -0.418 - k * 0.019
                reg = "white" if k % 2 == 0 else "cyan"
                P.append(Part(tube_path([t + V((x, -0.006, z)), t + V((x, 0.04, z))], [0.0075, 0.0068], 6), RID[reg], one, 1, "tuft"))
    return P


# --------------------------------------------------------------- assembly

def tone_paint(region, p):
    r = REGIONS[region][0]
    if r in ("trousers", "trousers_dark"):
        return 0.9 + 0.1 * smoothstep(0.12, 0.8, p.z)
    if r == "helmet":
        return 0.97 + 0.08 * smoothstep(1.72, 1.82, p.z)
    if r == "skin":
        return 0.94 + 0.06 * smoothstep(1.5, 1.58, p.z) if p.z > 1.4 else 1.0
    if r == "vest":
        return 0.93 + 0.07 * smoothstep(0.96, 1.3, p.z)
    return 1.0


def assemble(name, parts, rig, ao_dist=0.16, ao_strength=0.75):
    bm, regions, owners = merge_parts(parts, name + "_scratch")
    ao = bake_ao(bm, rays=40, dist=ao_dist, strength=ao_strength)
    colors, uvs, weights = [], [], []
    for v in bm.verts:
        reg = regions[v.index]
        tone = ao[v.index] * tone_paint(reg, v.co)
        rgb = region_rgb(REGIONS[reg][0])
        colors.append(tuple(min(255.0, c * tone) for c in rgb))
        uvs.append(((reg + 0.5) / 64.0, min(1.0, tone / TONE_SCALE)))
        weights.append(limit_weights(parts[owners[v.index]].rule(v.co)))
    ob = build_skinned_object(name, bm, colors, uvs, weights, rig)
    bm.free()
    return ob


def make_rig():
    data = bpy.data.armatures.new("worker")
    rig = bpy.data.objects.new("worker", data)
    bpy.context.scene.collection.objects.link(rig)
    bpy.context.view_layer.objects.active = rig
    bpy.ops.object.mode_set(mode='EDIT')
    eb = {}
    for (n, par, at) in BONES:
        b = data.edit_bones.new(n)
        b.head = at
        b.tail = (at[0], at[1], at[2] + 0.06)
        b.roll = 0.0
        if par:
            b.parent = eb[par]
        eb[n] = b
    bpy.ops.object.mode_set(mode='OBJECT')
    for pb in rig.pose.bones:
        pb.rotation_mode = 'QUATERNION'
    return rig


# --------------------------------------------------------------- clips

def qeul(x, y, z):
    qx = Quaternion((1, 0, 0), math.radians(x))
    qy = Quaternion((0, 1, 0), math.radians(y))
    qz = Quaternion((0, 0, 1), math.radians(z))
    return qx @ qy @ qz


L1, L2 = 0.42, 0.40


def leg_ik(hip_h, fwd, hips_x=0.0):
    """Thigh, shin and foot x turns that bring the ankle fwd metres in front of
    the hip joint and hip_h below it, the foot flat (degrees)."""
    d = math.sqrt(hip_h * hip_h + fwd * fwd)
    d = min(d, (L1 + L2) * 0.9995)
    a_t = math.atan2(fwd, hip_h)
    a_h = math.acos(max(-1, min(1, (L1 * L1 + d * d - L2 * L2) / (2 * L1 * d))))
    knee = math.pi - math.acos(max(-1, min(1, (L1 * L1 + L2 * L2 - d * d) / (2 * L1 * L2))))
    thigh = math.degrees(a_t + a_h) - hips_x
    shin = -math.degrees(knee)
    foot = -(hips_x + thigh + shin)
    return thigh, shin, foot


def gait(t, stride, stance, lift, hip_base, bob, lean, arm_amp, elbow, run=0.0):
    """A walk or run cycle at phase t (0..1). Returns {bone: (x, y, z)} and hips offset."""
    pose = {}
    ph = 2 * math.pi * t
    hips_dy = 0.0
    feet = {}
    for side, off in (("_l", 0.0), ("_r", 0.5)):
        u = (t + off) % 1.0
        if u < stance:
            s = u / stance
            f = stride / 2 * (0.5 - s) * 2 * (stance / 1.0) / stance * 0.5
            f = (0.5 - s) * stride * stance
            h = 0.0
            roll = -12 * smoothstep(0.65, 1.0, s) + 8 * (1 - smoothstep(0.0, 0.15, s))
        else:
            s = (u - stance) / (1 - stance)
            e = 0.5 - 0.5 * math.cos(math.pi * s)
            f = (-0.5 + e) * stride * stance
            h = lift * math.sin(math.pi * s) ** 1.2
            roll = -18 * (1 - smoothstep(0.0, 0.4, s)) + 6 * smoothstep(0.6, 1.0, s)
        feet[side] = (f, h, roll)
    hips_dy = bob * math.cos(2 * ph) - bob
    hips_y = hip_base + hips_dy
    sway = 0.012 * math.sin(ph + 0.4) * (1 - run)
    hips_yaw = (7 + 4 * run) * math.sin(ph)
    pose["hips"] = (0.0, hips_yaw, 2.0 * math.cos(ph) * (1 - run))
    for side in ("_l", "_r"):
        f, h, roll = feet[side]
        hh = (hips_y - 0.03) - (0.1 + h)
        th, sh, ft = leg_ik(hh, f, 0.0)
        pose["thigh" + side] = (th, 0.0, 0.0)
        pose["shin" + side] = (sh, 0.0, 0.0)
        pose["foot" + side] = (ft + roll, 0.0, 0.0)
    pose["spine"] = (-lean + 1.5 * math.cos(2 * ph), -hips_yaw * 1.15, -1.5 * math.cos(ph) * (1 - run))
    pose["head"] = (lean * 0.55 - 2 * math.cos(2 * ph + 0.5), hips_yaw * 0.3, 1.0 * math.cos(ph))
    swing = math.sin(ph - 0.25)
    pose["arm_l"] = (-arm_amp * swing + 4, 0.0, -6 - 3 * run)
    pose["arm_r"] = (arm_amp * swing + 4, 0.0, 6 + 3 * run)
    pose["fore_l"] = (elbow + 0.5 * arm_amp * max(0.0, -math.sin(ph - 0.7)), 0.0, 0.0)
    pose["fore_r"] = (elbow + 0.5 * arm_amp * max(0.0, math.sin(ph - 0.7)), 0.0, 0.0)
    pose["hand_l"] = (5 * math.sin(ph - 1.2), 0.0, 4.0)
    pose["hand_r"] = (-5 * math.sin(ph - 1.2), 0.0, -4.0)
    pose["tool"] = (30.0, 0.0, 0.0)
    return pose, (sway, hips_y - 0.95, 0.0)


def stance_pose(drop, lean, feet, t, extra=None):
    """A planted working stance: hips dropped, both feet planted at
    (fwd, side_shift) and the legs solved."""
    pose = {}
    hips_y = 0.95 - drop
    for side, (f, sx) in feet.items():
        th, sh, ft = leg_ik(hips_y - 0.03 - 0.1, f, 0.0)
        pose["thigh" + side] = (th, 0.0, sx)
        pose["shin" + side] = (sh, 0.0, 0.0)
        pose["foot" + side] = (ft, 0.0, -sx)
    pose["spine"] = (-lean, 0.0, 0.0)
    pose["head"] = (lean * 0.5, 0.0, 0.0)
    return pose, [0.0, hips_y - 0.95, 0.0]


def clip_idle(t):
    ph = 2 * math.pi * t
    br = math.sin(ph * 4)
    look = math.sin(ph) * 0.8 + 0.2 * math.sin(3 * ph + 1)
    pose = {}
    shift = 0.012 * math.sin(ph)
    for side, sg in (("_l", -1), ("_r", 1)):
        th, sh, ft = leg_ik(0.95 - 0.006 - 0.03 - 0.1 + 0.01 * sg * math.sin(ph), 0.01, 0.0)
        pose["thigh" + side] = (th, 0.0, sg * 2.0)
        pose["shin" + side] = (sh, 0.0, 0.0)
        pose["foot" + side] = (ft, 0.0, -sg * 2.0)
    pose["hips"] = (0.0, 2 * math.sin(ph), -1.5 * math.sin(ph))
    pose["spine"] = (-2 + 1.2 * br, -1.5 * math.sin(ph), 1.5 * math.sin(ph))
    pose["head"] = (2 - 0.8 * br + 3 * max(0.0, math.sin(2 * ph + 2)), 10 * look, 0.0)
    pose["arm_l"] = (2 + 1.0 * br, 0.0, -5 - 1.0 * br)
    pose["arm_r"] = (2 + 1.0 * br, 0.0, 5 + 1.0 * br)
    pose["fore_l"] = (10 + 2 * br, 0.0, 0.0)
    pose["fore_r"] = (12 + 2 * br, 0.0, 0.0)
    pose["hand_l"] = (0.0, 0.0, 4.0)
    pose["hand_r"] = (0.0, 0.0, -4.0)
    pose["tool"] = (30.0, 0.0, 0.0)
    return pose, (shift, -0.006, 0.0)


def work_clip(drop, lean, feet, rock, t, left):
    ph = 2 * math.pi * t
    s = math.sin(ph)
    c = math.cos(ph)
    f2 = {k: (v[0] + rock[0] * s * (1 if k == "_l" else -1) * 0.0, v[1]) for k, v in feet.items()}
    pose, off = stance_pose(drop + rock[1] * (0.5 - 0.5 * math.cos(2 * ph)), lean + rock[2] * s, f2, t)
    off[0] += rock[3] * s
    off[2] += rock[4] * s
    # refit the legs to the hips' shift so the feet stay planted
    for side, (f, sx) in feet.items():
        th, sh, ft = leg_ik(0.95 + off[1] - 0.03 - 0.1, f - (-off[2]), 0.0)
        pose["thigh" + side] = (th, 0.0, sx)
        pose["shin" + side] = (sh, 0.0, 0.0)
        pose["foot" + side] = (ft, 0.0, -sx)
    pose["hips"] = (0.0, rock[5] * s, rock[6] * s)
    sp = pose["spine"]
    pose["spine"] = (sp[0], -rock[5] * s * 0.8, -rock[6] * s * 0.6)
    pose["head"] = (pose["head"][0] - 8, rock[5] * s * 0.3, 0.0)
    pose.update(left(ph))
    # the right arm reaches down and forward; the game's IK replaces it
    pose["arm_r"] = (50 + 6 * s, 0.0, 14)
    pose["fore_r"] = (20, 0.0, 0.0)
    pose["hand_r"] = (0.0, 0.0, 0.0)
    pose["tool"] = (10.0, 0.0, 0.0)
    return pose, tuple(off)


def clip_sweep(t):
    return work_clip(0.25, 32, {"_l": (0.2, 4.0), "_r": (-0.12, -3.0)}, (0.0, 0.012, 2.0, 0.03, 0.0, 9.0, 3.0), t,
                     lambda ph: {"arm_l": (38 + 3 * math.sin(ph), 0.0, -8), "fore_l": (46, 0.0, 0.0), "hand_l": (10.0, 0.0, 6.0)})


def clip_vacuum(t):
    return work_clip(0.26, 30, {"_l": (0.26, 3.0), "_r": (-0.16, -3.0)}, (0.0, 0.01, 3.0, 0.0, -0.045, 4.0, 1.5), t,
                     lambda ph: {"arm_l": (14, 0.0, -14), "fore_l": (70, 0.0, -10), "hand_l": (0.0, 0.0, 30.0)})


def clip_scrub(t):
    ph = 2 * math.pi * t
    pose, off = stance_pose(0.65, 46, {"_l": (0.16, 10.0), "_r": (0.0, -10.0)}, t)
    s = math.sin(ph)
    off = (0.015 * s, off[1] + 0.006 * math.cos(2 * ph), 0.0)
    for side, (f, sx) in {"_l": (0.16, 10.0), "_r": (0.0, -10.0)}.items():
        th, sh, ft = leg_ik(0.95 + off[1] - 0.03 - 0.1, f, 0.0)
        pose["thigh" + side] = (th, 0.0, sx + (8 if side == "_l" else -8))
        pose["shin" + side] = (sh, 0.0, 0.0)
        pose["foot" + side] = (ft, 0.0, -sx)
    pose["hips"] = (0.0, 6 * s, 2 * s)
    pose["spine"] = (-46 + 2 * math.cos(2 * ph), -5 * s, -2 * s)
    pose["head"] = (10, 2 * s, 0.0)
    pose["arm_l"] = (44, 0.0, -10)
    pose["fore_l"] = (40, 0.0, 0.0)
    pose["hand_l"] = (20.0, 0.0, 10.0)
    pose["arm_r"] = (60 + 8 * s, 0.0, 10)
    pose["fore_r"] = (30, 0.0, 0.0)
    pose["hand_r"] = (0.0, 0.0, 0.0)
    pose["tool"] = (0.0, 0.0, 0.0)
    return pose, off


def clip_carry(t):
    # walking with the tool carried low at the right side, its head trailing
    # behind and a little down; the left arm swings
    pose, off = gait(t, 1.5, 0.6, 0.06, 0.93, 0.018, 3, 20, 14)
    ph = 2 * math.pi * t
    b = 2.0 * math.sin(ph - 0.25)
    pose["arm_r"] = (-4 + b, 0.0, 9)
    pose["fore_r"] = (24, 0.0, 0.0)
    pose["hand_r"] = (-36, 0.0, -4)
    pose["tool"] = (-66.0, 0.0, 0.0)
    return pose, off


def clip_build(t):
    # a place: bend down, set something on the floor in front, rise (one shot)
    k = math.sin(math.pi * smoothstep(0.0, 1.0, t))
    pose, off = stance_pose(0.05 + 0.42 * k, 10 + 38 * k, {"_l": (0.12, 6.0), "_r": (-0.06, -6.0)}, t)
    reach = smoothstep(0.15, 0.55, t) * (1 - smoothstep(0.7, 1.0, t))
    for s, sfx in ((-1, "_l"), (1, "_r")):
        pose["arm" + sfx] = (10 + 62 * reach + 10 * k, 0.0, s * 10)
        pose["fore" + sfx] = (14 + 30 * (1 - reach) * k, 0.0, -s * 10)
        pose["hand" + sfx] = (10 * reach, 0.0, -s * 20)
    pose["head"] = (14 * k, 0.0, 0.0)
    pose["tool"] = (30.0, 0.0, 0.0)
    return pose, tuple(off)


CLIPS = [
    ("idle", clip_idle, 4.0),
    ("walk", lambda t: gait(t, 1.5, 0.58, 0.085, 0.925, 0.016, 5, 24, 14), 1.0),
    ("run", lambda t: gait(t, 2.6, 0.38, 0.17, 0.91, 0.03, 13, 46, 62, run=1.0), 1.0),
    ("sweep", clip_sweep, 1.0),
    ("vacuum", clip_vacuum, 1.0),
    ("scrub", clip_scrub, 1.0),
    ("carry", clip_carry, 1.0),
    ("build", clip_build, 1.6),
]


def bake_clips(rig, fps=30):
    rig.animation_data_create()
    for (name, fn, dur) in CLIPS:
        act = bpy.data.actions.new(name)
        act.use_fake_user = True
        rig.animation_data.action = act
        n = int(round(dur * fps))
        for f in range(n + 1):
            pose, off = fn((f / n) % 1.0 if name != "build" else f / n)
            for pb in rig.pose.bones:
                e = pose.get(pb.name, (0.0, 0.0, 0.0))
                pb.rotation_quaternion = qeul(*e)
                pb.keyframe_insert("rotation_quaternion", frame=f)
            hp = rig.pose.bones["hips"]
            # pose location in the bone's frame: x, up, back
            hp.location = (off[0], off[1], off[2])
            hp.keyframe_insert("location", frame=f)
        for pb in rig.pose.bones:
            pb.rotation_quaternion = (1, 0, 0, 0)
            pb.location = (0, 0, 0)
        tr = rig.animation_data.nla_tracks.new()
        tr.name = name
        tr.strips.new(name, 0, act)
        rig.animation_data.action = None


# share kept per part name where it differs from ek_bl.DECIMATE: the face whole
# so its shading stays smooth, hands lighter
PART_DEC = {n: 1.0 for n in ("skull", "nose", "ear_in", "eye", "iris", "pupil", "glint", "lash", "brow",
                             "mouth", "dimple", "sideburn")}
PART_DEC.update({"ear": 0.5, "neck": 0.5, "hair": 0.4, "fist": 0.5, "knuckle": 0.5, "palm": 0.5, "thumb": 0.4, "finger": 0.25, "band": 0.4, "collar": 0.4, "stripe": 0.5, "vest_strap": 0.5, "strap": 0.5,
                 "pelvis": 0.5, "shirt": 0.5,
                 "belt": 0.25, "hem": 0.25, "vest_edge": 0.25, "vest_hem": 0.25, "rib": 0.4})


def main():
    reset_scene()
    ek_bl.DECIMATE = 0.22
    rig = make_rig()
    parts = body_parts() + head_parts() + pack_parts()
    vest_bvh = bvh_of([next(p.cage for p in parts if p.name == "vest")])
    parts.append(strap_part(vest_bvh))
    for p in parts:
        if p.dec is None:
            p.dec = PART_DEC.get(p.name)
    body = assemble("body", parts, rig)
    stats = {"body_vertices": len(body.data.vertices), "body_triangles": sum(len(p.vertices) - 2 for p in body.data.polygons)}
    for tn in ("broom", "vacuum", "shovel", "toothbrush"):
        ob = assemble("tool_" + tn, tool_parts(tn), rig, ao_dist=0.08, ao_strength=0.6)
        stats["tool_" + tn + "_triangles"] = sum(len(p.vertices) - 2 for p in ob.data.polygons)
    bake_clips(rig)
    export_glb(OUT)
    if REGIONS_OUT:
        reg = [{"name": r[0], "key": r[1], "mul": list(r[2]) if r[2] else [1, 1, 1], "rgb": [round(c, 3) for c in region_rgb(r[0])]} for r in REGIONS]
        with open(REGIONS_OUT, "w", newline="\n") as fh:
            json.dump({"tone_scale": TONE_SCALE, "u_cells": 64, "regions": reg}, fh, indent=1)
            fh.write("\n")
    print("STATS", json.dumps(stats))
    print("STATS parts", json.dumps(sorted(PART_TRIS.items(), key=lambda kv: -kv[1])[:40]))


main()
