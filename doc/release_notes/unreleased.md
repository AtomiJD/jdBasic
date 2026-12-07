# Unreleased (since v1.4.0)

## New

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
- A scene that uses none of the new properties is drawn as before, byte for
  byte.

## Fixed
