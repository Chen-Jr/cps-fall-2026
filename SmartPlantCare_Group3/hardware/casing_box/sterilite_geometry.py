# Sterilite Ultra Latch 28 L + 17 L nested shell, sizes in mm.
# EST = guessed, measure it and change it here and in draw_nested.py

# 28 L (30 qt) box, sterilite.com spec
B28_OUT = (460, 311, 292)          # 18 1/8 x 12 1/4 x 11 1/2 in
B28_IN_FLOOR = (356, 251)          # interior at bottom 14 x 9 7/8 in
B28_IN_H = 273                     # 10 3/4 in

# 17 L (18 qt) box, same footprint
B17_OUT = (460, 311, 178)          # 18 1/8 x 12 1/4 x 7 in
B17_IN_FLOOR = (356, 251)          # EST: same mould family as the 28 L
B17_IN_H = 160                     # EST

NEST_Z = 175                       # EST: table to underside of the 17 L floor
FLOOR_T = 5                        # EST: floor thickness

# pot (from photos: measure before cutting)
POT_TOP = 200                      # EST across the top
POT_H = 220                        # EST
POT_BASE = 140                     # EST base size
POT_X0 = 108                       # EST: pot centre from the left end of the inside floor

# pot platform: a big lidded plastic container turned upside down, its lid flange on the tank floor.
# The pump and the float switch sit inside it. It has flood holes, so it fills with water.
PLAT_L, PLAT_D = 330, 230          # EST: lid flange footprint
PLAT_H = 110                       # EST: lid flange to the top face (the pot stands on this)
PLAT_LID_T = 6                     # EST: lid thickness; things inside stand on the lid
PLAT_DISPLACE = 0.8                # EST L taken up by the platform plastic, pump and float cup
FLOOD_HOLES = (6, 8, 12)           # count, diameter, height above the lid (mm)
EXIT_HOLE = 20                     # hole in the platform top for the tube, wires and air

# hole in the 17 L floor: pot width at the 17 L floor height + 2 cm
HOLE = 180                         # EST, square with rounded corners
NOTCH = (25, 40)                   # notch on the right edge of the hole: tube, wires, funnel

PUMP_H = 30                        # EST mini pump height
FLOAT_TRIP = PUMP_H + 10           # float reads EMPTY ~10 mm above the pump top
FLOAT_STAND_H = 35                 # EST cup under the float switch
FILL = 70
POT_CLEAR = 30                     # so the pot can't wick
def litres(level_mm):
    return B28_IN_FLOOR[0] * B28_IN_FLOOR[1] * level_mm / 1e6

# electronics end (uncut right part of the 17 L floor)
EL_AREA = (158, 251)               # EST free floor right of the hole
EL_BOX = (120, 190)
LID_CUT = 260                      # where the lid gets cut

# Anker SOLIX PS30 (strapped round the outside of the 28 L)
PANEL_SEG = 226; PANEL_H = 272; PANEL_T = 18

ZIP_HOLE = 4                       # zip tie holes

if __name__ == '__main__':
    tot = NEST_Z + B17_OUT[2]
    print('shell height ~', tot, 'mm (17 L nested into the 28 L; EST nesting)')
    fill, trip = litres(FILL) - PLAT_DISPLACE, litres(FLOAT_TRIP) - PLAT_DISPLACE * FLOAT_TRIP / FILL
    print('water at fill ~', round(fill, 1), 'L; left at float trip ~', round(trip, 1), 'L; usable ~', round(fill - trip, 1),
          'L, about', int((fill - trip) / 0.4), 'days at the 400 mL daily cap (28 L floor 356 x 251, less the platform plastic and pump)')
    pot_base_z = FLOOR_T + PLAT_H
    print('pot base', pot_base_z, 'mm above the table; clearance over the fill line', pot_base_z - FILL - FLOOR_T, 'mm (need >=', POT_CLEAR, ')')
    print('platform top to the 17 L floor underside', NEST_Z - pot_base_z, 'mm (needs >= 10; a platform taller than about', NEST_Z - FLOOR_T - 10, 'mm would hit it)')
    print('gap round the platform: about', (B28_IN_FLOOR[0] - PLAT_L) // 2, 'mm at each end,', (B28_IN_FLOOR[1] - PLAT_D) // 2, 'mm front and back: no room for the pump beside it')
    print('if the platform did NOT flood it would hold out', round(PLAT_L * PLAT_D * FILL / 1e6, 1), 'L of the', round(litres(FILL), 1),
          'L and lift about', round(PLAT_L * PLAT_D * FILL / 1e6, 1), 'kg: it must flood')
    print('hole in the 17 L floor ~', HOLE, 'x', HOLE, 'mm (EST); electronics floor ~', EL_AREA[0], 'x', EL_AREA[1], 'mm')
    print('head: tank floor to drip point ~', pot_base_z + POT_H + 20, 'mm')
