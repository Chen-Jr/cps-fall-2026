// printed shell (later option, not used for the nested box build). OpenSCAD 2021.01
// Units: mm. Origin: centre of the shell footprint, z = 0 at the underside of the floor.
// Walls: +Y wall = "front/pocket wall" (Anker output pocket + cable gland hole).
//        Corner C2 (+X,+Y) = DKARDU charger cup; corner C1 (-X,-Y) = 18650 holder cup.
//
// Export one part:  openscad -D 'part="lower"' -o lower.stl unit_casing.scad
// part = "assembly" | "lower" | "upper" | "lid" | "shelf" | "ledge"

part = "assembly";

// main shell
S        = 208;     // outer side of the square shell
H        = 275;     // outer height of walls (>= 272, panel height)
t        = 2.4;     // wall thickness
floor_t  = 3;       // floor thickness

// split / lap joint
split_z  = 80;      // height where lower and upper parts meet
collar_h = 12;      // height of the lap collar on the lower part (goes inside upper part)
collar_t = 2.4;     // collar thickness
fit_clr  = 0.25;    // clearance between collar and upper wall (raise to 0.3-0.4 if tight)
band_h   = 8;       // thickened band below the split that carries the collar
joint_x  = 60;      // M3 joint screws at +/- joint_x on every wall
m3_d     = 3.4;     // M3 clearance hole
m3_cs_d  = 6.4;     // countersink diameter (M3 flat head)
m3_nut   = 5.7;     // M3 nut across flats (+clearance)
m3_nut_h = 2.6;     // nut trap depth

// Anker PS30 panel retention
panel_t      = 18;   // folded panel thickness
ledge_len    = 150;  // length of each bottom ledge (centred on its wall)
ledge_tongue = 25;   // part of the ledge plate that runs UNDER the floor (screwed)
ledge_depth  = 21.5; // ledge projection outside the wall (panel_t + clearance + lip)
ledge_th     = 5;    // ledge plate thickness (= shell stands 5 mm high on the ledges)
ledge_lip_h  = 4;    // upturned lip at the outer edge of the ledge
ledge_lip_t  = 2.5;
ledge_scr_x  = 55;   // ledge screws at +/- this x
ledge_scr_in = 12;   // ledge screw distance inward from outer wall face
strap_w      = 25;   // Velcro strap slot width
strap_h      = 4;    // strap slot height
strap_x      = 55;   // 2 slots per wall at +/- strap_x
strap_z      = H - 25;

// Anker output (junction) pocket on +Y wall
jp_w       = 100;    // pocket width (along wall)
jp_h       = 80;     // pocket height at the wall face
jp_zc      = H/2;    // pocket centre height
jp_x       = 0;      // pocket centre offset along the wall
jp_depth   = 25;     // how far the pocket goes inward (behind the wall)
jp_wall    = 2;      // pocket box wall thickness
cable_d    = 12.5;   // cable hole (PG7 gland) in the pocket back plate
cable_x    = jp_x + jp_w/2 - 12;  // towards corner C2 (DKARDU)
cable_dz   = 0;      // cable hole height offset from pocket centre

// vents (condensation / charger heat)
vent_d = 6;
// [rotation of wall (0=+Y,90=-X,180=-Y,270=+X), position along wall, z]
vents = [[90, 0, H-15], [180, 0, H-15], [270, -85, 100]];   // last one: next to C2

// lid
lid_t      = 5;     // top plate thickness
lip_h      = 4;     // lip (plug) that drops inside the walls
lid_clr    = 0.4;   // clearance per side for the lip
mini_w     = 122;   // pocket for the 120 x 120 mini panel
mini_depth = 3;
lid_wire_d = 8;     // wire hole (for a grommet), at the pocket edge
lid_wire_pos = [0, 122/2 - 6];  // over the shelf/breadboard side

// floor saucer ring
ring_id = 182;      // saucer 7 in (~178 mm) + clearance
ring_t  = 2;
ring_h  = 10;

// electronics shelf
shelf_h    = 190;   // shelf underside above the floor top
shelf_len  = 199;   // along X (rests on ribs on the -X and +X walls)
shelf_dep  = 199;   // along Y (199 = full width)
shelf_t    = 2.4;
shelf_rim  = 5;     // stiffening rim height
rib_w      = 6;     // support rib projection (45 deg underside)
slot_w     = 40;    // sensor cable slot over the pot (X)
slot_l     = 60;    // (Y)
slot_pos   = [0, 0];
slot_lip   = 5;     // drip lip height around the slot
corner_cut = 22;    // corner notches in the shelf for wires from corner columns
tie_pairs  = [[-70,60],[-35,60],[0,60],[35,60],[70,60],[-70,25],[70,25],
              [-70,-35],[70,-35],[-40,-75],[0,-75],[40,-75]];

// corner holders
// C1: upright 18650 holder 77.5 x 21 x 21.5 in corner (-X,-Y)
c1_in = [22.5, 23];  c1_z = 45; c1_hgt = 25;
// C2: DKARDU board ~33 x 23 x 10 standing vertically, corner (+X,+Y)
c2_in = [25, 11.5];  c2_z = 60; c2_hgt = 18; c2_gap = 5;  // gap from side wall (airflow)

// derived
Si      = S - 2*t;                       // inner side
Sc_out  = S - 2*(t + fit_clr);           // collar outer
Sc_in   = Sc_out - 2*collar_t;           // collar inner
shelf_z = floor_t + shelf_h;
jp_z0   = jp_zc - jp_h/2;
jp_z1   = jp_zc + jp_h/2;
$fn = 48;
eps = 0.01;

assert(H >= 272, "H must be >= 272 (panel height)");
assert(jp_z0 > split_z + collar_h + 2, "Pocket overlaps the lap joint: raise jp_zc or lower split_z");
assert(jp_z1 < shelf_z - 3, "Pocket top must be below the shelf");
assert(jp_h > 2*jp_depth + 10, "Pocket too shallow for its depth (45 deg slopes)");
assert(H - split_z <= 220 && split_z + collar_h <= 220, "Part taller than 220 mm");

// helpers
module sq(s, h, z=0) { translate([-s/2, -s/2, z]) cube([s, s, h]); }
module on_walls() { for (a = [0, 90, 180, 270]) rotate([0, 0, a]) children(); }
// horizontal hole through the +Y wall at (x,z)
module wall_hole(x, z, d) { translate([x, S/2 + 1, z]) rotate([90, 0, 0]) cylinder(d=d, h=t + 2); }
module cs_hole_wall(x, z) {     // countersunk from outside of +Y wall
  wall_hole(x, z, m3_d);
  translate([x, S/2 + eps, z]) rotate([90, 0, 0]) cylinder(d1=m3_cs_d, d2=m3_d, h=(m3_cs_d - m3_d)/2);
}
// YZ polygon extruded along X (poly x -> world y, poly y -> world z)
module yz_extrude(w) { translate([-w/2, 0, 0]) rotate([90, 0, 90]) linear_extrude(w) children(); }

// lower part
module lower() {
  zb = split_z - band_h - (fit_clr + collar_t);
  difference() {
    union() {
      difference() { sq(S, split_z); sq(Si, split_z + 1, floor_t); }
      // thickened band (45 deg underside) carrying the collar
      difference() {
        sq(Si + eps, split_z - zb, zb);
        hull() { sq(Si + 2*eps, eps, zb - eps); sq(Sc_in, split_z - zb + 1 - (fit_clr + collar_t), zb + fit_clr + collar_t); }
      }
      // collar
      difference() { sq(Sc_out, collar_h, split_z); sq(Sc_in, collar_h + 1, split_z - 0.5); }
      // saucer ring
      translate([0, 0, floor_t - eps]) difference() { cylinder(d=ring_id + 2*ring_t, h=ring_h, $fn=120); cylinder(d=ring_id, h=ring_h + 1, $fn=120); }
      corner_holders();
    }
    // joint screw holes through collar
    on_walls() for (x = [-joint_x, joint_x])
      translate([x, S/2 + 1, split_z + collar_h/2]) rotate([90, 0, 0]) cylinder(d=m3_d, h=t + fit_clr + collar_t + 3);
    // ledge screw holes in floor, countersunk from inside
    on_walls() for (x = [-ledge_scr_x, ledge_scr_x]) translate([x, S/2 - ledge_scr_in, 0]) {
      translate([0, 0, -1]) cylinder(d=m3_d, h=floor_t + 2);
      translate([0, 0, floor_t - (m3_cs_d - m3_d)/2 + eps]) cylinder(d1=m3_d, d2=m3_cs_d, h=(m3_cs_d - m3_d)/2);
    }
  }
}

// open-top cup against the +Y wall inner face; inner = [along X, out from wall]
module cup(inner, z, hgt, w=2) {
  ox = inner[0] + 2*w; oy = inner[1] + w;
  difference() {
    union() {
      translate([-ox/2, S/2 - t - oy, z]) cube([ox, oy + eps, hgt]);
      // 45 deg support wedge under the cup floor
      hull() {
        translate([-ox/2, S/2 - t - oy, z]) cube([ox, oy + eps, eps]);
        translate([-ox/2, S/2 - t - eps, z - oy - 1]) cube([ox, eps, eps]);
      }
    }
    translate([-inner[0]/2, S/2 - t - inner[1], z + w]) cube([inner[0], inner[1] + eps, hgt]);
    // cable-tie slots through the side walls
    for (sx = [-1, 1]) translate([sx*(ox/2 - w/2) - 1.5, S/2 - t - oy/2 - 2, z + hgt - 9]) cube([3, 4, 5]);
  }
}
module corner_holders() {
  // C2 DKARDU: corner (+X,+Y), against +Y wall, c2_gap from +X wall
  translate([Si/2 - c2_gap - (c2_in[0] + 4)/2, 0, 0]) cup(c2_in, c2_z, c2_hgt);
  // C1 18650 holder: corner (-X,-Y)
  rotate([0, 0, 180]) translate([Si/2 - (c1_in[0] + 4)/2, 0, 0]) cup(c1_in, c1_z, c1_hgt);
}

// upper part
module pocket_cavity2d() {
  y0 = S/2 + 1; yi = S/2 - t; yb = yi - jp_depth;
  polygon([[y0, jp_z0], [yi, jp_z0], [yb, jp_z0 + jp_depth], [yb, jp_z1 - jp_depth], [yi, jp_z1], [y0, jp_z1]]);
}
module pocket_solid() {
  intersection() {
    translate([jp_x, 0, 0]) yz_extrude(jp_w + 2*jp_wall) offset(delta=jp_wall) pocket_cavity2d();
    translate([-S/2, -S/2, split_z]) cube([S, S - t/2, H]);   // keep inside the wall face
  }
}
module ribs() {
  for (sx = [-1, 1]) mirror([sx < 0 ? 1 : 0, 0, 0])
    translate([Si/2, -shelf_dep/2, shelf_z]) rotate([-90, 0, 0])
      linear_extrude(shelf_dep) polygon([[eps, 0], [-rib_w, 0], [eps, rib_w]]);
}
module upper() {
  difference() {
    union() {
      difference() { sq(S, H - split_z, split_z); sq(Si, H, split_z - 1); }
      pocket_solid();
      ribs();
    }
    translate([jp_x, 0, 0]) yz_extrude(jp_w) pocket_cavity2d();
    // PG7 cable hole in the pocket back plate
    translate([cable_x, S/2 - t - jp_depth + 1, jp_zc + cable_dz]) rotate([90, 0, 0]) cylinder(d=cable_d, h=jp_wall + 2);
    // joint screws (countersunk from outside)
    on_walls() for (x = [-joint_x, joint_x]) cs_hole_wall(x, split_z + collar_h/2);
    // Velcro strap slots
    on_walls() for (x = [-strap_x, strap_x]) translate([x - strap_w/2, S/2 - t - 1, strap_z - strap_h/2]) cube([strap_w, t + 2, strap_h]);
    // vents
    for (v = vents) rotate([0, 0, v[0]]) wall_hole(v[1], v[2], vent_d);
  }
}

// lid (print lip-down, flat on the bed)
module lid() {
  P = Si - 2*lid_clr;
  difference() {
    union() {
      sq(P, lip_h + eps);
      // plate overhangs the lip by only ~2.8 mm per side: prints fine without supports
      sq(S, lid_t, lip_h);
    }
    sq(mini_w, mini_depth + 1, lip_h + lid_t - mini_depth);
    translate([lid_wire_pos[0], lid_wire_pos[1], -1]) cylinder(d=lid_wire_d, h=lip_h + lid_t + 2);
  }
}

// shelf (print flat)
module shelf() {
  L = shelf_len; D = shelf_dep; w = 2;
  module outline() {
    difference() {
      square([L, D], center=true);
      for (sx = [-1, 1], sy = [-1, 1]) translate([sx*L/2, sy*D/2]) rotate(45) square(corner_cut*1.414, center=true);
    }
  }
  difference() {
    union() {
      linear_extrude(shelf_t) outline();
      linear_extrude(shelf_t + shelf_rim) difference() { outline(); offset(delta=-w) outline(); }
      translate([slot_pos[0], slot_pos[1], 0]) linear_extrude(shelf_t + slot_lip) square([slot_w + 2*w, slot_l + 2*w], center=true);
    }
    translate([slot_pos[0], slot_pos[1], -1]) linear_extrude(shelf_t + slot_lip + 2) square([slot_w, slot_l], center=true);
    // cable-tie anchor slot pairs (for ties up to 3.6 mm wide)
    for (p = tie_pairs) for (dx = [-3.5, 3.5]) translate([p[0] + dx - 1, p[1] - 2, -1]) cube([2, 4, shelf_t + 2]);
  }
}

// bottom ledge (print flat, as modelled)
module ledge() {   // local: +Y wall, z=0 is the shell underside
  difference() {
    union() {
      translate([-ledge_len/2, S/2 - ledge_tongue, -ledge_th]) cube([ledge_len, ledge_tongue + ledge_depth, ledge_th]);
      translate([-ledge_len/2, S/2 + ledge_depth - ledge_lip_t, -eps]) cube([ledge_len, ledge_lip_t, ledge_lip_h]);
    }
    for (x = [-ledge_scr_x, ledge_scr_x]) translate([x, S/2 - ledge_scr_in, 0]) {
      translate([0, 0, -ledge_th - 1]) cylinder(d=m3_d, h=ledge_th + 2);
      translate([0, 0, -ledge_th - eps]) cylinder(d=m3_nut/cos(30), h=m3_nut_h, $fn=6);
    }
  }
}

// previews
module ghosts() {
  // pot + saucer
  %translate([0, 0, floor_t]) cylinder(d=178, h=15);
  %translate([0, 0, floor_t + 8]) cylinder(d1=110, d2=160, h=140);
  // folded panel, pinwheel
  for (a = [0, 90, 180, 270]) rotate([0, 0, a])
    %translate([-S/2, S/2, 0]) cube([S + panel_t, panel_t, 272]);
}
module assembly() {
  color("SteelBlue") lower();
  color("LightSteelBlue") upper();
  color("SlateGray") translate([0, 0, H - lip_h]) lid();
  color("Orange") translate([0, 0, shelf_z]) shelf();
  color("DimGray") on_walls() ledge();
}

if (part == "assembly") { assembly(); ghosts(); }
else if (part == "assembly_noghost") assembly();
else if (part == "lower") lower();
else if (part == "upper") translate([0, 0, -split_z]) upper();      // prints upright
else if (part == "lid") lid();                                      // lip on the bed
else if (part == "shelf") shelf();
else if (part == "ledge") translate([0, -S/2, ledge_th]) ledge();   // print 4 of these
