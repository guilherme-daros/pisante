"""Writes the 3D model of the Alpha RD901F-40-00D potentiometer, which KiCad does not ship. Needs CadQuery.

    python make_potentiometer.py <output.step>

Dimensions are from Alpha's drawing, in mm; x and y as in KiCad's footprint, with y up. The shaft comes in several
lengths: this is the 15 mm one. Details the drawing does not dimension are only for looks.
"""
import sys

import cadquery as cq

AXIS = (7.5, -2.5)
SHAFT = 15.0  # above the mounting surface
TOP = 10.0    # mounting surface above the board


def block(x0, x1, y0, y1, z0, z1):
    return cq.Workplane("XY").box(x1 - x0, y1 - y0, z1 - z0, centered=False).translate((x0, y0, z0))


def cylinder(radius, z0, z1):
    return cq.Workplane("XY").center(*AXIS).circle(radius).extrude(z1 - z0).translate((0, 0, z0))


base = block(1.0, 12.35, -7.25, 2.25, 2.5, 6.5)
front = block(1.0, 12.35, -7.25, 2.25, 6.5, TOP).edges("|Z").chamfer(0.6)
bushing = cylinder(3.5, TOP, TOP + 5.0).faces(">Z").chamfer(0.4)
shaft = cylinder(3.0, TOP + 5.0, TOP + SHAFT).faces(">Z").chamfer(0.5)
shaft = shaft.cut(block(AXIS[0] + 1.5, AXIS[0] + 4, AXIS[1] - 4, AXIS[1] + 4, TOP + SHAFT - 7, TOP + SHAFT + 1))
metal = front.union(bushing)
for y in (2.3, -7.3):  # bracket legs, in the oval holes
    metal = metal.union(block(6.7, 8.3, y - 0.4, y + 0.4, -3.5, TOP - 1))
pins = cq.Workplane("XY")
for y in (0.0, -2.5, -5.0):
    pins = pins.union(block(-0.15, 0.15, y - 0.4, y + 0.4, -3.5, 3.6)).union(block(-0.15, 1.5, y - 0.4, y + 0.4, 3.3, 3.6))

model = cq.Assembly(name="RD901F-40-00D")
model.add(base, name="base", color=cq.Color(0.05, 0.05, 0.06))
model.add(metal, name="body", color=cq.Color(0.62, 0.62, 0.60))
model.add(shaft, name="shaft", color=cq.Color(0.78, 0.78, 0.78))
model.add(pins, name="pins", color=cq.Color(0.80, 0.78, 0.70))
model.export(sys.argv[1])
