"""The attic depot: a timber drop-off with a plank chute and a rope winch.

blender -b --factory-startup --python depot.py -- out.glb

Built for the depot size [3, 2, 3] (sx 3, sh 2.2, sz 3) in the depot's own
frame as EKMODEL.Depot draws it: the back wall at -x, the field side at +x.
The parts stay inside the boxes EKVIEW collides with (back wall, hopper,
roof); the three faces of the sign are blank panels where the game writes
the name. One mesh, one material, colours and occlusion in COLOR_0.
"""
import math
import random
import sys

import bmesh
import bpy
from mathutils import Matrix, Vector as V

sys.path.insert(0, __file__.rsplit("/", 1)[0])
import ek_bl as ek  # noqa: E402

SX, SZ, SH = 3.0, 3.0, 2.2
PAD = SX + 0.6
ROOF_Y = SH + 0.25
SIGN_Y = SH + 1.38
SIGN_W = min(SZ + 0.4, 3.6)
SIGN_APO = SIGN_W / (2 * math.sqrt(3))

COL = {
    "wood": (150, 104, 66), "wood_dark": (112, 76, 48), "wood_light": (178, 130, 86),
    "wood_end": (196, 152, 104), "iron": (74, 76, 84), "bolt": (120, 122, 128),
    "hazard": (238, 188, 44), "hazard_dark": (42, 40, 42), "rope": (200, 168, 112),
    "panel": (188, 68, 48), "frame": (128, 86, 54), "hole": (34, 26, 22),
    "glass": (255, 222, 140), "moss": (118, 118, 76), "shingle": (138, 92, 60),
    "trim": (186, 60, 44), "cream": (236, 222, 190),
    "paint": (240, 236, 226), "crate": (176, 132, 84),
}

rng = random.Random(7)
regions = []      # per region: (r, g, b)
parts = []


def G(x, y, z):
    """Game frame (y up, field side +x) to Blender (z up)."""
    return V((x, -z, y))


def region(key, jitter=0.0):
    c = COL[key]
    if jitter > 0:
        k = 1.0 + rng.uniform(-jitter, jitter)
        h = rng.uniform(-jitter, jitter) * 0.5
        c = (c[0] * k * (1 + h), c[1] * k, c[2] * k * (1 - h))
    regions.append(tuple(max(0.0, min(255.0, v)) for v in c))
    return len(regions) - 1


def chamfer_box(cx, cy, cz, sx, sy, sz, bevel=0.012, rot=None):
    """A box in the game frame, centred, with its edges cut at 45 degrees."""
    cg = ek.Cage()
    bm = cg.bm
    bmesh.ops.create_cube(bm, size=1.0)
    for v in bm.verts:
        v.co = V((v.co.x * sx, v.co.y * sz, v.co.z * sy))
    b = min(bevel, 0.45 * min(sx, sy, sz))
    if b > 0:
        bmesh.ops.bevel(bm, geom=bm.edges[:] + bm.verts[:], offset=b, segments=1, affect='EDGES', profile=0.5)
    m = rot if rot is not None else Matrix.Identity(3)
    c = G(cx, cy, cz)
    for v in bm.verts:
        v.co = c + m @ v.co
    return cg


def cylinder(p0, p1, r, n=12, bevel=0.0):
    """A closed cylinder between two game-frame points."""
    a, b = G(*p0), G(*p1)
    return ek.tube_path([a, b], [r, r], n, cap0=True, cap1=True)


def add(cage, key, name, jitter=0.0, levels=0, smooth=False):
    parts.append(ek.Part(cage, region(key, jitter), lambda p: {}, levels, name, smooth))


def rot_game(yaw=0.0, pitch=0.0, roll=0.0):
    """Turns about game y (yaw), game z (pitch) and game x (roll), in degrees, as Blender matrices."""
    return (Matrix.Rotation(math.radians(yaw), 3, 'Z') @ Matrix.Rotation(math.radians(pitch), 3, 'Y')
            @ Matrix.Rotation(math.radians(roll), 3, 'X'))


# ------------------------------------------------------------------ platform

def platform():
    h = PAD / 2
    # deck boards along x, 12 across z, each a little different
    n = 12
    w = PAD / n
    for k in range(n):
        z = -h + (k + 0.5) * w
        # boards meet end to end at staggered joints
        cut = -0.6 + 1.2 * ((k * 7) % 5) / 4.0
        for (x0, x1) in ((-h + 0.13, cut - 0.006), (cut + 0.006, h - 0.13)):
            add(chamfer_box((x0 + x1) / 2, 0.038, z, x1 - x0, 0.044, w - 0.014, 0.008), "wood", "deck", 0.1)
            for xe in (x0 + 0.05, x1 - 0.05):
                for dz in (-w * 0.25, w * 0.25):
                    add(cylinder((xe, 0.058, z + dz), (xe, 0.063, z + dz), 0.009, 6), "bolt", "nail")
    # sills along the four edges, the front and back ones hazard-painted
    for s in (-1, 1):
        add(chamfer_box(s * (h - 0.065), 0.034, 0, 0.13, 0.068, PAD, 0.014), "wood_dark", "sill", 0.05)
        add(chamfer_box(0, 0.034, s * (h - 0.065), PAD - 0.26, 0.068, 0.13, 0.014), "wood_dark", "sill", 0.05)
        # diagonal stripes on the sills at z = +-(h - 0.065), as the code depot paints them
        m = 14
        for k in range(m):
            x = -h + 0.13 + (k + 0.5) * (PAD - 0.26) / m
            seg = (PAD - 0.26) / m
            cg = ek.Cage()
            zc = s * (h - 0.065)
            y = 0.0695
            sk = 0.05
            quad = [G(x - seg / 2 - sk, y, zc - 0.055), G(x + seg / 2 - sk, y, zc - 0.055),
                    G(x + seg / 2 + sk, y, zc + 0.055), G(x - seg / 2 + sk, y, zc + 0.055)]
            vs = cg.verts(list(reversed(quad)))
            cg.face(vs)
            add(cg, "hazard" if k % 2 == 0 else "hazard_dark", "stripe")
    # a painted arrow into the zone at the field side, pointing to -x
    ax = SX / 2 - 0.4
    cg = ek.Cage()
    y = 0.0615
    shaft = [G(ax + 0.3, y, -0.06), G(ax - 0.05, y, -0.06), G(ax - 0.05, y, 0.06), G(ax + 0.3, y, 0.06)]
    cg.face(cg.verts(shaft))
    head = [G(ax - 0.05, y, -0.15), G(ax - 0.3, y, 0.0), G(ax - 0.05, y, 0.15)]
    cg.face(cg.verts(head))
    add(cg, "paint", "arrow")


# ------------------------------------------------------------------ frame

def frame():
    top = ROOF_Y
    for (px, pz) in ((-SX / 2, -SZ / 2), (-SX / 2, SZ / 2), (SX / 2, -SZ / 2), (SX / 2, SZ / 2)):
        add(chamfer_box(px, (0.06 + top) / 2, pz, 0.17, top - 0.06, 0.17, 0.02), "wood", "post", 0.08)
        # iron shoe and cap
        add(chamfer_box(px, 0.06 + 0.11, pz, 0.21, 0.22, 0.21, 0.01), "iron", "shoe")
        for j in range(3):
            add(chamfer_box(px, 0.36 + j * 0.1, pz, 0.18, 0.1, 0.18, 0.006), "hazard" if j % 2 == 0 else "hazard_dark", "post_band")
        add(chamfer_box(px, top - 0.09, pz, 0.21, 0.16, 0.21, 0.01), "iron", "cap")
        for dy in (0.06 + 0.06, 0.06 + 0.16, top - 0.14, top - 0.04):
            for (dx, dz) in ((0.106, 0.0), (-0.106, 0.0), (0.0, 0.106), (0.0, -0.106)):
                add(cylinder((px + dx * 0.96, dy, pz + dz * 0.96), (px + dx * 1.1, dy, pz + dz * 1.1), 0.014, 6), "bolt", "bolt")
        # knee braces into the two beams that meet at the post
        for (bx, bz) in ((-math.copysign(1, px), 0), (0, -math.copysign(1, pz))):
            a = (px + bx * 0.08, top - 0.52, pz + bz * 0.08)
            b = (px + bx * 0.5, top - 0.02, pz + bz * 0.5)
            mid = ((a[0] + b[0]) / 2, (a[1] + b[1]) / 2, (a[2] + b[2]) / 2)
            ln = math.dist(a, b)
            m = V((1, 0, 0)).rotation_difference(G(*b) - G(*a)).to_matrix()
            add(chamfer_box(*mid, ln, 0.09, 0.09, 0.012, rot=m), "wood_dark", "brace", 0.08)
    # beams around the top, joists across
    for s in (-1, 1):
        add(chamfer_box(0, top + 0.09, s * SZ / 2, SX + 0.34, 0.18, 0.15, 0.016), "wood_dark", "beam", 0.05)
        add(chamfer_box(s * SX / 2, top + 0.09, 0, 0.15, 0.18, SZ + 0.34, 0.016), "wood_dark", "beam", 0.05)
    for k in range(5):
        z = -SZ / 2 + (k + 1) * SZ / 6
        add(chamfer_box(0, top + 0.1, z, SX, 0.14, 0.09, 0.012), "wood", "joist", 0.08)


def roof():
    top = ROOF_Y + 0.18
    half = (SX + 0.75) / 2
    # deck of boards under the shingles, its edge boards showing
    add(chamfer_box(0, top + 0.025, 0, 2 * half - 0.02, 0.05, 2 * half - 0.02, 0.01), "wood_dark", "roof_deck")
    for s in (-1, 1):
        add(chamfer_box(0, top + 0.03, s * (half - 0.02), 2 * half + 0.02, 0.09, 0.05, 0.01), "trim", "fascia")
        add(chamfer_box(s * (half - 0.02), top + 0.03, 0, 0.05, 0.09, 2 * half + 0.02, 0.01), "trim", "fascia")
    # shingle rows overlapping from the back to the front, each shingle tilted
    rows = 8
    y0 = top + 0.05
    depth = (2 * half - 0.1) / rows
    for r in range(rows):
        x = -half + 0.05 + (r + 0.5) * depth
        n = 9
        w = (2 * half - 0.1) / n
        off = (r % 2) * w * 0.5
        for k in range(n + (r % 2)):
            z = -half + 0.05 + off + (k + 0.5) * w - (w * 0.5 if r % 2 else 0)
            z0, z1 = max(z - w / 2, -half + 0.05), min(z + w / 2, half - 0.05)
            if z1 - z0 < 0.08:
                continue
            m = rot_game(pitch=-6 + rng.uniform(-1.5, 1.5))
            key = "moss" if rng.random() < 0.03 else ("trim" if r % 2 == 0 else "cream")
            add(chamfer_box(x + depth * 0.1, y0 + 0.03 + r * 0.002, (z0 + z1) / 2, depth * 1.25, 0.03, z1 - z0 - 0.012, 0.008, rot=m),
                key, "shingle", 0.12)
    # ridge cap along z at the field edge, so the roof reads thick from the field
    add(chamfer_box(half - 0.08, y0 + 0.07, 0, 0.16, 0.05, 2 * half - 0.06, 0.012), "cream", "ridge")


# ------------------------------------------------------------------ wall and chute

HOLE = (-0.46, 0.46, 0.3, 1.02)   # z0, z1, y0, y1 of the opening in the back wall


def wall():
    x0, x1 = -(SX / 2 + 0.3), -(SX / 2 - 0.02)
    xc = -(SX / 2 + 0.12)
    t = 0.12
    n = 8
    hgt = (ROOF_Y - 0.06) / n
    for k in range(n):
        y = 0.06 + (k + 0.5) * hgt
        yb0, yb1 = y - hgt / 2, y + hgt / 2
        spans = [(-SZ / 2, SZ / 2)]
        if yb1 > HOLE[2] and yb0 < HOLE[3]:
            spans = [(-SZ / 2, HOLE[0]), (HOLE[1], SZ / 2)]
        for (z0, z1) in spans:
            add(chamfer_box(xc + rng.uniform(-0.006, 0.006), y, (z0 + z1) / 2, t, hgt - 0.012, z1 - z0, 0.012), "wood", "board", 0.12)
    # boards above and below the opening, cut at its edges
    for (y0, y1) in ((0.06, HOLE[2]), (HOLE[3], 0.06 + hgt * math.ceil((HOLE[3] - 0.06) / hgt))):
        if y1 - y0 > 0.02:
            add(chamfer_box(xc, (y0 + y1) / 2, 0, t, y1 - y0 - 0.01, HOLE[1] - HOLE[0], 0.01), "wood", "board", 0.12)
    # battens on the field side, the dark mouth, an iron frame round it
    for z in (-1.2, -0.62, 0.62, 1.2):
        add(chamfer_box(x1 - 0.015, (0.06 + ROOF_Y) / 2, z, 0.04, ROOF_Y - 0.1, 0.11, 0.01), "wood_dark", "batten", 0.06)
    add(chamfer_box(xc - 0.02, (HOLE[2] + HOLE[3]) / 2, 0, 0.1, HOLE[3] - HOLE[2], HOLE[1] - HOLE[0], 0.0), "hole", "mouth")
    fz = (HOLE[1] - HOLE[0]) / 2 + 0.04
    add(chamfer_box(x1 + 0.005, HOLE[3] + 0.03, 0, 0.04, 0.07, 2 * fz + 0.07, 0.008), "iron", "mouth_frame")
    for s in (-1, 1):
        add(chamfer_box(x1 + 0.005, (HOLE[2] + HOLE[3]) / 2 + 0.015, s * fz, 0.04, HOLE[3] - HOLE[2] + 0.09, 0.07, 0.008), "iron", "mouth_frame")
    # the back face, plain, so the wall reads solid from behind
    add(chamfer_box(x0 + 0.03, (0.06 + ROOF_Y) / 2, 0, 0.06, ROOF_Y - 0.06, SZ + 0.06, 0.01), "wood_dark", "wall_back")


def chute():
    """The hopper: a plank bin against the wall, open on top, its floor
    sloping down into the opening in the wall, a painted rim round its top."""
    xf = -(SX / 2 - 0.72) - 0.03       # front face of the bin
    xb = -(SX / 2 - 0.02)              # the wall
    zh = 0.9
    hf, hb = 1.0, 1.32                 # rim height at the front and at the wall
    t = 0.06
    # front wall: three boards
    for k in range(3):
        y0 = 0.06 + k * (hf - 0.06) / 3
        y1 = 0.06 + (k + 1) * (hf - 0.06) / 3
        add(chamfer_box(xf, (y0 + y1) / 2, 0, t, y1 - y0 - 0.01, 2 * zh, 0.012), "wood", "bin_front", 0.12)
    # side walls: boards whose tops follow the sloping rim
    for s in (-1, 1):
        for k in range(3):
            y0 = 0.06 + k * (hf - 0.06) / 3
            y1 = 0.06 + (k + 1) * (hf - 0.06) / 3
            add(chamfer_box((xf + xb) / 2, (y0 + y1) / 2, s * zh, abs(xb - xf), y1 - y0 - 0.01, t, 0.012), "wood", "bin_side", 0.12)
        cg = ek.Cage()
        z0, z1 = s * zh - t / 2, s * zh + t / 2
        quad_o = [G(xf - t / 2, hf, z0), G(xb, hf, z0), G(xb, hb, z0)]
        quad_i = [G(xf - t / 2, hf, z1), G(xb, hf, z1), G(xb, hb, z1)]
        cg.grid([quad_o, quad_i], closed_u=True, cap0=True, cap1=True)
        add(cg, "wood", "bin_side_top", 0.1)
    # painted rim along the front and up the sloping sides
    add(chamfer_box(xf, hf + 0.03, 0, t + 0.05, 0.06, 2 * zh + t + 0.05, 0.012), "hazard", "rim")
    ln = math.hypot(xb - xf, hb - hf)
    ang = math.atan2(hb - hf, xb - xf)
    for s in (-1, 1):
        m = Matrix.Rotation(-ang, 3, "Y")
        add(chamfer_box((xf + xb) / 2, (hf + hb) / 2 + 0.03, s * zh, ln + 0.04, 0.06, t + 0.05, 0.012, rot=m), "hazard", "rim")
    # iron straps over the front corners and the middle of each side
    for s in (-1, 1):
        add(chamfer_box(xf - 0.01, (0.06 + hf) / 2, s * (zh - 0.04), t + 0.03, hf - 0.08, 0.07, 0.006), "iron", "strap")
        add(chamfer_box((xf + xb) / 2, (0.06 + hf) / 2, s * (zh + 0.01), 0.07, hf - 0.08, t + 0.03, 0.006), "iron", "strap")
        for y in (0.3, 0.75):
            add(cylinder((xf - 0.045, y, s * (zh - 0.04)), (xf - 0.06, y, s * (zh - 0.04)), 0.014, 6), "bolt", "bolt")
    # inside: a floor sloping from the front down into the opening, dark below
    yf, yw = 0.62, HOLE[2] + 0.02
    lnf = math.hypot(xb - xf, yf - yw)
    angf = math.atan2(yf - yw, xb - xf)
    m = Matrix.Rotation(angf, 3, "Y")
    add(chamfer_box((xf + xb) / 2 + 0.02, (yf + yw) / 2, 0, lnf, 0.04, 2 * zh - t, 0.008, rot=m), "wood_light", "bin_floor", 0.06)
    for k in (-1, 0, 1):
        add(chamfer_box((xf + xb) / 2 + 0.02, (yf + yw) / 2 + 0.022, k * 0.5, lnf * 0.98, 0.012, 0.025, 0.004, rot=m), "wood_dark", "bin_slat")
    add(chamfer_box((xf + xb) / 2 - t / 2, 0.06 + (yw - 0.06) / 2, 0, abs(xb - xf) - 2 * t, yw - 0.07, 2 * zh - 2 * t, 0.0), "hole", "bin_shadow")


def winch():
    """A rope drum on two cheeks against the wall, a crank wheel, a hook."""
    x = -(SX / 2 - 0.2)
    y = 1.78
    z0, z1 = 0.52, 0.92
    for z in (z0 - 0.03, z1 + 0.03):
        add(chamfer_box(x - 0.08, y - 0.12, z, 0.3, 0.42, 0.05, 0.01), "iron", "cheek")
    add(cylinder((x, y, z0), (x, y, z1), 0.085, 16), "wood_dark", "drum")
    for k in range(7):
        z = z0 + 0.03 + k * (z1 - z0 - 0.06) / 6
        add(ek.tube_path(ek.ring_pts(G(x, y, z), V((1, 0, 0)), V((0, 0, 1)), 0.098, 0.098, 14) +
                         [ek.ring_pts(G(x, y, z), V((1, 0, 0)), V((0, 0, 1)), 0.098, 0.098, 14)[0]],
                         [0.016] * 15, 6, cap0=False, cap1=False), "rope", "coil", 0.04)
    add(cylinder((x, y, z1 + 0.05), (x, y, z1 + 0.13), 0.022, 8), "iron", "axle")
    # crank wheel with four spokes and a handle
    zc = z1 + 0.12
    ring = ek.ring_pts(G(x, y, zc), V((1, 0, 0)), V((0, 0, 1)), 0.16, 0.16, 20)
    add(ek.tube_path(ring + [ring[0]], [0.016] * 21, 6, cap0=False, cap1=False), "iron", "wheel")
    for k in range(4):
        a = k * math.pi / 2 + 0.4
        add(cylinder((x, y, zc), (x + 0.16 * math.cos(a), y + 0.16 * math.sin(a), zc), 0.011, 6), "iron", "spoke")
    hx, hy = x + 0.16 * math.cos(0.4), y + 0.16 * math.sin(0.4)
    add(cylinder((hx, hy, zc), (hx, hy, zc + 0.13), 0.022, 8), "wood_light", "handle")
    # the rope off the drum and its hook
    rz = (z0 + z1) / 2
    add(cylinder((x + 0.09, y, rz), (x + 0.09, 1.28, rz), 0.013, 6), "rope", "rope")
    hook = [G(x + 0.09, 1.28, rz), G(x + 0.09, 1.2, rz), G(x + 0.12, 1.13, rz), G(x + 0.17, 1.15, rz), G(x + 0.17, 1.2, rz)]
    add(ek.tube_path(hook, [0.018, 0.018, 0.017, 0.015, 0.012], 8), "iron", "hook")


# ------------------------------------------------------------------ sign

def sign():
    # the post on the roof up to the sign, as the code depot stands it
    add(cylinder((0, ROOF_Y + 0.25, 0), (0, SIGN_Y - 0.4, 0), 0.075, 12), "wood_dark", "sign_post")
    add(chamfer_box(0, ROOF_Y + 0.3, 0, 0.26, 0.1, 0.26, 0.012), "iron", "sign_foot")
    for f in range(3):
        fy = math.radians(90 + f * 120)
        fs, fc = math.sin(fy), math.cos(fy)
        cx, cz = SIGN_APO * fs, SIGN_APO * fc
        m = rot_game(yaw=math.degrees(fy))
        # a timber frame and a painted panel: its front lies where the code puts the letters
        add(chamfer_box(cx, SIGN_Y, cz, SIGN_W, 0.8, 0.12, 0.02, rot=m), "frame", "sign_frame", 0.04)
        add(chamfer_box(cx, SIGN_Y, cz, SIGN_W - 0.14, 0.66, 0.14, 0.008, rot=m), "panel", "sign_panel")
        lx = (math.cos(fy), -math.sin(fy))
        for sx_ in (-1, 1):
            for sy_ in (-1, 1):
                bx = cx + lx[0] * sx_ * (SIGN_W / 2 - 0.045)
                bz = cz + lx[1] * sx_ * (SIGN_W / 2 - 0.045)
                add(cylinder((bx + fs * 0.055, SIGN_Y + sy_ * 0.33, bz + fc * 0.055), (bx + fs * 0.075, SIGN_Y + sy_ * 0.33, bz + fc * 0.075), 0.016, 6),
                    "bolt", "sign_bolt")
    # caps over the open top and bottom: a flat triangle of boards and a small peak
    rc = 2 * SIGN_APO + 0.12
    for cap in (0, 1):
        y = SIGN_Y + (0.4 if cap == 0 else -0.4)
        cg = ek.Cage()
        pts = []
        for f in range(3):
            a = math.radians(60 + f * 120 + 90)
            pts.append(G(rc * math.sin(a) * 0.98, y, rc * math.cos(a) * 0.98))
        top = [p + V((0, 0, 0.04 if cap == 0 else -0.04)) for p in pts]
        cg.grid([pts, top], closed_u=True, cap0=True, cap1=True)
        add(cg, "frame", "sign_cap")
    add(cylinder((0, SIGN_Y + 0.44, 0), (0, SIGN_Y + 0.56, 0), 0.05, 10), "iron", "sign_finial")


# ------------------------------------------------------------------ lamps and props

def lanterns():
    for z in (-SZ * 0.3, SZ * 0.3):
        x, y = SX * 0.25, ROOF_Y - 0.05
        add(cylinder((x, ROOF_Y + 0.02, z), (x, y - 0.14, z), 0.008, 6), "iron", "lamp_chain")
        add(chamfer_box(x, y - 0.17, z, 0.13, 0.03, 0.13, 0.008), "iron", "lamp_top")
        add(chamfer_box(x, y - 0.27, z, 0.1, 0.17, 0.1, 0.004), "glass", "lamp_glass")
        add(chamfer_box(x, y - 0.37, z, 0.13, 0.03, 0.13, 0.008), "iron", "lamp_base")
        for (dx, dz) in ((-1, -1), (-1, 1), (1, -1), (1, 1)):
            add(chamfer_box(x + dx * 0.055, y - 0.27, z + dz * 0.055, 0.018, 0.19, 0.018, 0.003), "iron", "lamp_bar")


def props():
    # a crate in the back corner beside the hopper, a bucket and a rope coil at the other
    cx, cz = -1.12, -1.2
    add(chamfer_box(cx, 0.06 + 0.2, cz, 0.42, 0.4, 0.4, 0.02), "crate", "crate", 0.05)
    for y in (0.1, 0.4):
        add(chamfer_box(cx, 0.06 + y, cz, 0.44, 0.06, 0.42, 0.008), "wood_dark", "crate_band")
    for s in (-1, 1):
        add(chamfer_box(cx + s * 0.205, 0.06 + 0.25, cz, 0.03, 0.42, 0.42, 0.006), "wood_dark", "crate_band")
    bx, bz = -1.15, 1.22
    add(ek.lathe([(0.0, 0.065), (0.13, 0.065), (0.15, 0.3), (0.0, 0.3)], 14, center=G(bx, 0, bz), cap0=True, cap1=True), "wood_light", "bucket", 0.06)
    for y in (0.1, 0.26):
        r = 0.13 + 0.02 * (y - 0.065) / 0.235
        ring = ek.ring_pts(G(bx, y, bz), V((1, 0, 0)), V((0, 1, 0)), r + 0.006, r + 0.006, 14)
        add(ek.tube_path(ring + [ring[0]], [0.008] * 15, 4, cap0=False, cap1=False), "iron", "bucket_band")
    for k in range(4):
        rr = 0.16 - k * 0.028
        ring = ek.ring_pts(G(-0.95 + 0.0, 0.08 + k * 0.012, 1.05), V((1, 0, 0)), V((0, 1, 0)), rr, rr * 0.9, 14)
        add(ek.tube_path(ring + [ring[0]], [0.017] * 15, 6, cap0=False, cap1=False), "rope", "coil", 0.04)


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    out = argv[0] if argv else "depot.glb"
    ek.reset_scene()
    platform()
    frame()
    roof()
    wall()
    chute()
    winch()
    sign()
    lanterns()
    props()
    bm, regs, _ = ek.merge_parts(parts, "depot_scratch")
    ao = ek.bake_ao(bm, rays=40, dist=0.45, strength=0.7, smooth_passes=1)
    colors = []
    for v in bm.verts:
        c = regions[regs[v.index]]
        k = 0.45 + 0.55 * ao[v.index]
        colors.append((c[0] * k, c[1] * k, c[2] * k))
    uvs = [(0.0, 0.0)] * len(bm.verts)
    weights = [{}] * len(bm.verts)
    tris = sum(len(f.verts) - 2 for f in bm.faces)
    ob = ek.build_skinned_object("depot", bm, colors, uvs, weights, None)
    bm.free()
    for poly in ob.data.polygons:
        poly.use_smooth = False
    ek.export_glb(out, animations=False)
    lo = [min(v.co[i] for v in ob.data.vertices) for i in range(3)]
    hi = [max(v.co[i] for v in ob.data.vertices) for i in range(3)]
    print("STATS", {"triangles": tris, "vertices": len(ob.data.vertices), "parts": len(parts),
                    "bounds_blender": [round(x, 3) for x in lo + hi]})


main()
