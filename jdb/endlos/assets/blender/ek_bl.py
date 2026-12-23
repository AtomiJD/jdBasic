# ek_bl.py - shared helpers for the endlos asset scripts (Blender 5.x, headless).
# Geometry is built as low-poly cages in bmesh, smoothed by a subdivision
# modifier, then merged into one mesh with a colour per vertex. Coordinates
# are Blender's (z up); a model faces +y, which glTF export turns into -z.
import bpy, bmesh, math
from mathutils import Vector, Matrix, Quaternion, Euler
from mathutils.bvhtree import BVHTree

V = Vector


def reset_scene(fps=30):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    scn = bpy.context.scene
    scn.render.fps = fps
    scn.frame_start = 0
    return scn


def smoothstep(e0, e1, x):
    t = min(max((x - e0) / (e1 - e0), 0.0), 1.0)
    return t * t * (3 - 2 * t)


def lerp(a, b, t):
    return a + (b - a) * t


def interp_profile(prof, z):
    """prof: list of (key, values...) sorted by key; linear interpolation."""
    if z <= prof[0][0]:
        return list(prof[0][1:])
    for i in range(len(prof) - 1):
        a, b = prof[i], prof[i + 1]
        if a[0] <= z <= b[0]:
            t = (z - a[0]) / (b[0] - a[0])
            t = t * t * (3 - 2 * t)
            return [lerp(a[k], b[k], t) for k in range(1, len(a))]
    return list(prof[-1][1:])


def superellipse(a, rx, ry, p):
    c, s = math.cos(a), math.sin(a)
    x = rx * math.copysign(abs(c) ** (2.0 / p), c)
    y = ry * math.copysign(abs(s) ** (2.0 / p), s)
    return x, y


# ------------------------------------------------------------------ cages

class Cage:
    """A bmesh under construction with crease support."""

    def __init__(self):
        self.bm = bmesh.new()
        self.crease = self.bm.edges.layers.float.new("crease_edge")

    def verts(self, pts):
        return [self.bm.verts.new(p) for p in pts]

    def face(self, vs):
        try:
            return self.bm.faces.new(vs)
        except ValueError:
            return None

    def grid(self, rows, closed_u=False, cap0=False, cap1=False, crease_caps=0.0):
        """rows: list of rings (lists of Vector, same length). Quads between rows."""
        vrows = [self.verts(r) for r in rows]
        n = len(rows[0])
        last = n if closed_u else n - 1
        for j in range(len(vrows) - 1):
            a, b = vrows[j], vrows[j + 1]
            for i in range(last):
                i2 = (i + 1) % n
                self.face([a[i], a[i2], b[i2], b[i]])
        if cap0:
            f = self.face(list(reversed(vrows[0])))
            if f is not None and crease_caps > 0:
                for e in f.edges:
                    e[self.crease] = crease_caps
        if cap1:
            f = self.face(list(vrows[-1]))
            if f is not None and crease_caps > 0:
                for e in f.edges:
                    e[self.crease] = crease_caps
        return vrows

    def slab(self, outer, inner, closed_u=False):
        """A closed solid between two grids of the same shape (rows x cols)."""
        vo = self.grid(outer, closed_u)
        vi = self.grid(inner, closed_u)
        nr, nc = len(outer), len(outer[0])
        # the rims: first and last row, and first and last column when open
        def strip(a, b, closed):
            m = len(a)
            last = m if closed else m - 1
            for i in range(last):
                i2 = (i + 1) % m
                self.face([a[i], a[i2], b[i2], b[i]])
        strip(vo[0], vi[0], closed_u)
        strip(vo[-1], vi[-1], closed_u)
        if not closed_u:
            strip([r[0] for r in vo], [r[0] for r in vi], False)
            strip([r[-1] for r in vo], [r[-1] for r in vi], False)
        return vo, vi

    def finish(self):
        bm = self.bm
        bmesh.ops.remove_doubles(bm, verts=bm.verts, dist=1e-6)
        bmesh.ops.recalc_face_normals(bm, faces=bm.faces)
        return bm


def rounded_box(center, size, segs=(1, 1, 1), shape=None):
    """A box cage; shape(v) may move each vertex (local coords -0.5..0.5)."""
    cg = Cage()
    bm = cg.bm
    bmesh.ops.create_cube(bm, size=1.0)
    if max(segs) > 1:
        for axis, n in enumerate(segs):
            for k in range(1, n):
                co = [0, 0, 0]
                co[axis] = -0.5 + k / n
                no = [0, 0, 0]
                no[axis] = 1
                geom = bm.verts[:] + bm.edges[:] + bm.faces[:]
                bmesh.ops.bisect_plane(bm, geom=geom, plane_co=co, plane_no=no)
    for v in bm.verts:
        p = v.co.copy()
        if shape is not None:
            p = shape(p)
        v.co = V((center[0] + p.x * size[0], center[1] + p.y * size[1], center[2] + p.z * size[2]))
    return cg


def ring_pts(center, ax, ay, rx, ry, n, p=2.0, phase=0.0):
    pts = []
    for i in range(n):
        a = phase + 2 * math.pi * i / n
        x, y = superellipse(a, rx, ry, p)
        pts.append(center + ax * x + ay * y)
    return pts


def tube_path(path, radii, n, p=2.0, squash=1.0, ref=V((0, 0, 1)), cap0=True, cap1=True, roll=0.0):
    """Rings across a path of Vectors (radii per point), parallel transported."""
    cg = Cage()
    rows = []
    m = len(path)
    prev_x = None
    for k in range(m):
        if k == 0:
            t = (path[1] - path[0])
        elif k == m - 1:
            t = (path[-1] - path[-2])
        else:
            t = (path[k + 1] - path[k - 1])
        t.normalize()
        if prev_x is None:
            x = ref.cross(t)
            if x.length < 1e-6:
                x = V((1, 0, 0)).cross(t)
            x.normalize()
            if roll:
                x = Quaternion(t, roll) @ x
        else:
            x = prev_x - t * prev_x.dot(t)
            x.normalize()
        y = t.cross(x)
        prev_x = x
        r = radii[k]
        rows.append(ring_pts(path[k], x, y, r, r * squash, n, p))
    cg.grid(rows, closed_u=True, cap0=cap0, cap1=cap1)
    return cg


def lathe(profile, n, scale_xy=(1.0, 1.0), center=V((0, 0, 0)), cap0=False, cap1=False, rfun=None):
    """profile: list of (r, z). rfun(angle) scales the radius by direction."""
    cg = Cage()
    rows = []
    for (r, z) in profile:
        ring = []
        for i in range(n):
            a = 2 * math.pi * i / n
            f = rfun(a) if rfun else 1.0
            ring.append(center + V((math.cos(a) * r * f * scale_xy[0], math.sin(a) * r * f * scale_xy[1], z)))
        rows.append(ring)
    cg.grid(rows, closed_u=True, cap0=cap0, cap1=cap1)
    return cg


def ellipsoid(center, radii, nu=12, nv=8, deform=None):
    rows = []
    for j in range(1, nv):
        th = math.pi * j / nv
        ring = []
        for i in range(nu):
            a = 2 * math.pi * i / nu
            p = V((math.sin(th) * math.cos(a), math.sin(th) * math.sin(a), -math.cos(th)))
            if deform:
                p = deform(p)
            ring.append(V((center[0] + p.x * radii[0], center[1] + p.y * radii[1], center[2] + p.z * radii[2])))
        rows.append(ring)
    cg = Cage()
    vrows = cg.grid(rows, closed_u=True)
    bot = V((0, 0, -1))
    top = V((0, 0, 1))
    if deform:
        bot, top = deform(bot), deform(top)
    vb = cg.bm.verts.new(V((center[0] + bot.x * radii[0], center[1] + bot.y * radii[1], center[2] + bot.z * radii[2])))
    vt = cg.bm.verts.new(V((center[0] + top.x * radii[0], center[1] + top.y * radii[1], center[2] + top.z * radii[2])))
    n = nu
    for i in range(n):
        cg.face([vb, vrows[0][(i + 1) % n], vrows[0][i]])
        cg.face([vt, vrows[-1][i], vrows[-1][(i + 1) % n]])
    return cg


# ------------------------------------------------------------------ parts

class Part:
    def __init__(self, cage, region, rule, levels=1, name="part", smooth=True, dec=None):
        self.cage = cage
        self.region = region
        self.rule = rule
        self.levels = levels
        self.name = name
        self.smooth = smooth
        self.dec = dec


# share of the faces a subdivided part keeps (collapse decimation per part);
# a part with dec set keeps that share instead, 1.0 keeps it whole
DECIMATE = 1.0


def part_object(part, collection):
    bm = part.cage.finish()
    me = bpy.data.meshes.new(part.name)
    bm.to_mesh(me)
    bm.free()
    for poly in me.polygons:
        poly.use_smooth = part.smooth
    ob = bpy.data.objects.new(part.name, me)
    collection.objects.link(ob)
    if part.levels > 0:
        m = ob.modifiers.new("sub", 'SUBSURF')
        m.levels = part.levels
        m.render_levels = part.levels
        m.use_creases = True
        m.quality = 3
        m.boundary_smooth = 'ALL'
    ratio = 1.0
    if part.dec is not None:
        ratio = part.dec
    elif DECIMATE < 1.0 and (part.levels > 0 or len(me.polygons) > 300):
        ratio = DECIMATE if part.levels > 0 else min(1.0, DECIMATE * 1.5)
    if ratio < 1.0:
        d = ob.modifiers.new("dec", "DECIMATE")
        d.decimate_type = "COLLAPSE"
        d.ratio = ratio
        d.use_collapse_triangulate = True
    return ob


def evaluated_bmesh(ob):
    dg = bpy.context.evaluated_depsgraph_get()
    ev = ob.evaluated_get(dg)
    me = bpy.data.meshes.new_from_object(ev)
    bm = bmesh.new()
    bm.from_mesh(me)
    bpy.data.meshes.remove(me)
    return bm


PART_TRIS = {}


def merge_parts(parts, scratch_name="scratch"):
    """Evaluates each part and appends it to one bmesh. Returns (bm, per-vertex
    lists region[], part_index[])."""
    col = bpy.data.collections.new(scratch_name)
    bpy.context.scene.collection.children.link(col)
    total = bmesh.new()
    regions, owners = [], []
    for k, part in enumerate(parts):
        ob = part_object(part, col)
        bm = evaluated_bmesh(ob)
        me = bpy.data.meshes.new("tmp")
        bm.to_mesh(me)
        bm.free()
        before = len(total.verts)
        total.from_mesh(me)
        bpy.data.meshes.remove(me)
        added = len(total.verts) - before
        key = scratch_name + ":" + part.name
        PART_TRIS[key] = PART_TRIS.get(key, 0) + added * 2
        regions += [part.region] * added
        owners += [k] * added
        bpy.data.objects.remove(ob)
    bpy.data.collections.remove(col)
    total.verts.ensure_lookup_table()
    total.normal_update()
    return total, regions, owners


# ------------------------------------------------------------------ shading

def fib_dirs(n):
    out = []
    ga = math.pi * (3 - math.sqrt(5))
    for i in range(n):
        z = 1 - (i + 0.5) / n
        r = math.sqrt(max(0.0, 1 - z * z))
        a = ga * i
        out.append(V((r * math.cos(a), r * math.sin(a), z)))
    return out


def bake_ao(bm, rays=48, dist=0.2, strength=0.8, smooth_passes=2):
    """Ambient occlusion per vertex by casting rays over the hemisphere of its
    normal against the whole mesh. Deterministic. Returns a list 0..1 (1 open)."""
    bvh = BVHTree.FromBMesh(bm)
    dirs = fib_dirs(rays)
    ao = []
    for v in bm.verts:
        n = v.normal.normalized() if v.normal.length > 1e-8 else V((0, 0, 1))
        q = V((0, 0, 1)).rotation_difference(n)
        o = v.co + n * 0.0015
        occ, wsum = 0.0, 0.0
        for d in dirs:
            w = d.z
            dd = q @ d
            hit = bvh.ray_cast(o, dd, dist)
            wsum += w
            if hit[0] is not None:
                occ += w * (1.0 - hit[3] / dist) ** 0.5
        ao.append(1.0 - strength * occ / wsum)
    for _ in range(smooth_passes):
        nxt = list(ao)
        for v in bm.verts:
            s, c = ao[v.index] * 2, 2
            for e in v.link_edges:
                s += ao[e.other_vert(v).index]
                c += 1
            nxt[v.index] = s / c
        ao = nxt
    return ao


# ------------------------------------------------------------------ output

def build_skinned_object(name, bm, colors, uvs, weights, rig):
    """colors: [(r,g,b) 0..255] per vertex, written linear so glTF COLOR_0
    reads back the same 0..255; uvs per vertex; weights: [{bone: w}]."""
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    for poly in me.polygons:
        poly.use_smooth = True
    attr = me.color_attributes.new("Col", 'FLOAT_COLOR', 'POINT')
    for i, c in enumerate(colors):
        attr.data[i].color = (c[0] / 255.0, c[1] / 255.0, c[2] / 255.0, 1.0)
    me.color_attributes.active_color = attr
    me.color_attributes.render_color_index = 0
    uv = me.uv_layers.new(name="UVMap")
    for loop in me.loops:
        uv.data[loop.index].uv = uvs[loop.vertex_index]
    ob = bpy.data.objects.new(name, me)
    bpy.context.scene.collection.objects.link(ob)
    groups = {}
    for i, wmap in enumerate(weights):
        tot = sum(wmap.values())
        for b, w in wmap.items():
            if w <= 1e-4:
                continue
            if b not in groups:
                groups[b] = ob.vertex_groups.new(name=b)
            groups[b].add([i], w / tot, 'REPLACE')
    if rig is not None:
        ob.parent = rig
        m = ob.modifiers.new("arm", 'ARMATURE')
        m.object = rig
    mat = bpy.data.materials.get("vc") or bpy.data.materials.new("vc")
    me.materials.append(mat)
    return ob


def limit_weights(wmap, n=4):
    items = sorted(wmap.items(), key=lambda kv: (-kv[1], kv[0]))[:n]
    return {k: v for k, v in items if v > 1e-4}


def export_glb(path, animations=True):
    bpy.ops.export_scene.gltf(filepath=path, export_format='GLB', export_animations=animations,
                              export_animation_mode='ACTIONS', export_force_sampling=True, export_frame_step=1,
                              export_vertex_color='ACTIVE', export_all_vertex_colors=False,
                              export_try_sparse_sk=False, export_yup=True, export_apply=False,
                              export_image_format='NONE', export_materials='EXPORT',
                              export_anim_slide_to_zero=True, export_def_bones=False,
                              export_influence_nb=4, export_morph=False)
