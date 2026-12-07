# Unreleased (since v1.4.0)

## New

- **Compressed glTF and KTX2 pictures in SCENE** (#1446): the build flag
  `MESHOPT` (with `OPENGL`; `OS.FEATURE("MESHOPT")`) compiles in the decoder
  of meshoptimizer v1.3 (MIT, `libs/meshoptimizer`), and `SCENE.LOAD`
  decodes `EXT_meshopt_compression` and `KHR_meshopt_compression`; without
  it a file that requires them is an error and one that only uses them loads
  its uncompressed fallback. `KHR_draco_mesh_compression` loads its fallback
  or is an error naming the extension and the file. Textures read KTX2
  files with RGBA8, BC1, BC3 and BC7 levels without supercompression, also
  as the picture of `KHR_texture_basisu`; Basis Universal, zstd and zlib are
  refused with the reason in the warning.
- **`PHYSICS.JOINT(a, b, [options]) -> joint`** (#1417, 27dc95be): ties two
  bodies, or a body and the world: point, fixed, hinge with limits and a
  motor, slider, cone, distance and spring; `"breakforce"` breaks a joint and
  raises the event `PHYSICS.BREAK`. `PHYSICS.GET`, `PHYSICS.SET` and
  `PHYSICS.FREE` take joints; `PHYSICS.BODY` takes `"asleep"`, and bodies
  made in one frame are added to the world together.
- **SCENE node kinds `"lines"` and `"points"`** (#1445, 370a9b9c): strokes
  with a width in pixels or world units, a width and a colour per vertex,
  round joins and caps, dashes and their own antialiasing; dots round or
  square with a size per point and a soft edge. One node is one draw call,
  up to 1000000 vertices.
- **SCENE skeletons and clips** (#1441, acfd9d42, 918aff0b): a geometry takes
  `"joints"` and `"jointweights"`, a mesh `"bones"` (up to 256) and
  `"bindmatrices"`; the skin is laid on the graphics card, and lights,
  shadows, outlines, toon and instances follow it. The kind `"clip"` holds
  tracks of position, rotation, scale and morph weights (linear, step,
  cubicspline); a node plays up to 64 clips through `"animations"` with
  weight, speed, loop and fades, as a function of `SCENE.TIME`. Prefab, glTF
  and GLB save and load skins and animations.
- **SCENE environment light** (#1440, fedc62c6): a scene takes
  `"environment"` (an equirectangular PNG, JPG or Radiance `.hdr`, or a
  texture with six `"files"` as a cube map), `"environmentintensity"`,
  `"environmentrotation"` and `"background": "environment"`; lambert, phong
  and standard take its light, standard also its reflection by roughness.
- **SCENE shadows of point lights and cascades** (#1442, 936f5248): a
  `"point"` light takes `"castshadow"` and throws shadows in all six
  directions; a `"directional"` light takes `"cascades"` (1 to 4) and
  `"cascadesplit"` for sharp shadows near the camera over a large scene.
- **SCENE soft shadows from the size of a light** (#1463, e3d8b746): spot
  and point lights take `"lightsize"` in world units, a directional light
  `"lightangle"` in degrees; the edge of a shadow is sharp where the caster
  touches the surface and widens with the distance between them, also for
  the six faces of a point light and across cascades.
- **SCENE ambient occlusion** (#1443, 0a07b474): the camera takes
  `"occlusion"` (0 to 1) and `"occlusionradius"`; corners, contacts and
  creases darken, as the first step of the lens.
- **SCENE light through a surface** (#1462, 3b69d64c): lambert, phong,
  standard and toon take `"translucency"` (0 to 1) and
  `"translucentcolor"`; a paper screen, a lampshade or a leaf lit from
  behind glows on the front, shadows included. glTF export writes
  `KHR_materials_diffuse_transmission`.
- **SCENE coloured shadows** (#1464, 260a2680): a see-through mesh that
  casts lets through the share of the light its colour and opacity do not
  block, for spot, point and directional lights; stained glass throws
  coloured light.
- **SCENE glow per instance and sorted faces** (#1448, d483327c): a mesh
  with `"instances"` takes `"instanceemissive"`, a glow colour for each
  instance; `"sortfaces"` draws the triangles of a see-through mesh
  farthest first.
- **SCENE on macOS** (#1447, 7613688a): the engine builds and its tests
  pass on the Mac (M1) and on Linux under Mesa as on Windows.

## Changed

- **SCENE and TAPE against files from elsewhere** (#1480, #1453, 997243da,
  918aff0b): the built-in shapes have at most 16000000 vertices together; a
  prefab cannot name a Windows device; a path that is not valid UTF-8 or
  holds a NUL is an error; `SCENE.SAVE` and `TAPE.STOP` leave an existing
  `.part` file alone; a font that failed to load is read again only after
  it changed, and the font cache is capped; at most 1000000 clip tracks play
  at once, names have at most 1024 bytes and track paths 16384; in a
  compiled program the scene objects and a tape belong to the main program
  or to one `ASYNC` task.
- **SCENE against files from elsewhere and a second thread** (#1480, #1453,
  0109377d): glTF paths that are not valid UTF-8 or name a device are
  refused, morph targets are counted before they are filled, the clock of
  `SCENE.TIME` and the event queue of a tape are safe from an `ASYNC` task,
  and two spellings of one font path share one atlas.
- A scene that uses none of the new properties is drawn as before, byte for
  byte.

## Fixed
