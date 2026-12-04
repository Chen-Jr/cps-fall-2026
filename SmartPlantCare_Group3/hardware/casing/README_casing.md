# 3D-printed casing (not built)

This is an earlier design for a square 3D-printed PETG shell. We didn't build it: pot01 uses the nested Sterilite boxes in `../casing_box` instead. We left the files here in case someone wants to print it later.

`unit_casing.scad` is the OpenSCAD source (2021.01 or newer). The STLs are in `stl/` and preview images in `png/`. To export a part:

```
openscad -D 'part="upper"' -o stl/upper.stl unit_casing.scad
```

The parts are `lower`, `upper`, `lid`, `shelf`, `ledge` (print 4) and `assembly` (preview only). `stl/fast_1p6mm/` has thinner-walled versions of the lower and upper parts that print faster.

The shell is 208 mm square and 275 mm tall, split into two halves at 80 mm that slide together and are held with 8 M3 countersunk screws and nuts. The lid has a pocket for the small 5 V panel, the shelf holds the electronics, and the four ledges hold the bottom of the folded Anker panel. In total it's about 1.25 kg of PETG and roughly 27 h of printing (0.28 mm layers, 3 walls, 15 % infill), more on a slower printer. The 208 mm parts only just fit a 210 mm bed.

The main sizes are parameters at the top of the .scad file (`S`, `H`, wall thickness, split height and so on), and the file stops rendering if a part gets too big for a 220 mm bed.
