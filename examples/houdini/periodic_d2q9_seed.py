"""Paste into a Python SOP with no inputs, as described in periodic_d2q9.md."""

import hou

NX, NY = 8, 6
WEIGHTS = (4.0 / 9.0,) + (1.0 / 9.0,) * 4 + (1.0 / 36.0,) * 4

# Cell coordinate -> offsets to f0, f1, ..., f8. An absent cell stays at rest.
# This pulse changes populations but leaves initial density and momentum intact.
POPULATION_OFFSETS = {
    (NX - 1, NY - 1): (-0.04, 0.0, 0.0, 0.0, 0.0, 0.02, 0.0, 0.02, 0.0),
}

geo = hou.pwd().geometry()
geo.clear()
gx = geo.addAttrib(hou.attribType.Point, "grid_x", 0)
gy = geo.addAttrib(hou.attribType.Point, "grid_y", 0)
attrs = tuple(
    geo.addAttrib(hou.attribType.Point, f"f{q}", weight)
    for q, weight in enumerate(WEIGHTS)
)

for y in range(NY):
    for x in range(NX):
        point = geo.createPoint()
        point.setPosition(hou.Vector3(float(x), float(y), 0.0))
        point.setAttribValue(gx, x)
        point.setAttribValue(gy, y)
        offsets = POPULATION_OFFSETS.get((x, y))
        if offsets is not None:
            for attr, weight, offset in zip(attrs, WEIGHTS, offsets):
                point.setAttribValue(attr, weight + offset)
