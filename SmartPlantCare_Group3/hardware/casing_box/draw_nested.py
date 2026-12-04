# draws nested_shell_design.png (28 L + 17 L boxes, pot on a flooded platform). mm, EST = still to measure
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt
from matplotlib.patches import Rectangle, Polygon, FancyBboxPatch, Circle

L = 460            # outer length of both boxes
R_TOP, R_BOT, R_H = 460, 400, 292          # 28 L outer: top length, bottom length (taper EST), height
T_TOP, T_BOT, T_H = 460, 390, 178          # 17 L outer
T_Z = 175          # EST, ~170-185 from the photo
FLOOR_T = 5
LID_T = 6                                  # platform lid thickness (EST)
PLAT_L, PLAT_D, PLAT_H = 330, 230, 110     # platform: lid flange footprint and height (EST)
BODY_L = 314                               # platform body is a little narrower than its lid flange
POT_BASE, POT_TOP, POT_H = 140, 200, 220   # EST
POT_CX = 160
FILL, TRIP = 70, 40                        # water fill and float EMPTY level
HOLE = 180                                 # EST
NOTCH_W, NOTCH_D = 40, 25
WATER = '#90caf9'; BOX = '#546e7a'; POT = '#8d6e63'; SOIL = '#5d4037'; EL = '#ffcc80'; TUBE = '#1e88e5'; WIRE = '#c62828'
FX0, FX1 = 52, 408                         # inside floor, left and right (outer box starts at 0)
PX0, PX1 = (FX0 + FX1) / 2 - PLAT_L / 2, (FX0 + FX1) / 2 + PLAT_L / 2     # platform flange
BX0, BX1 = (FX0 + FX1) / 2 - BODY_L / 2, (FX0 + FX1) / 2 + BODY_L / 2     # platform body
PTOP = FLOOR_T + PLAT_H                    # top face of the platform (pot stands here)

def trap(ax, x0, z0, w_bot, w_top, h, **kw):
    cx = x0 + L / 2
    ax.add_patch(Polygon([(cx - w_bot / 2, z0), (cx + w_bot / 2, z0), (cx + w_top / 2, z0 + h), (cx - w_top / 2, z0 + h)], closed=True, **kw))

fig, (a, b) = plt.subplots(1, 2, figsize=(19, 8.8), gridspec_kw={'width_ratios': [1.1, 1]})
fig.suptitle('Unit shell (pot01): pot on a flooded platform that also holds the pump and float', fontsize=17, fontweight='bold', family='serif')

# ---------- front section ----------
a.set_title('Front view (cut through the middle), window side facing you', family='serif', fontsize=13)
a.add_patch(Rectangle((35, FLOOR_T), 390, FILL, color=WATER, alpha=.7, lw=0))
a.plot([30, 430], [FLOOR_T + TRIP] * 2, ls=':', color='#0d47a1'); a.text(432, FLOOR_T + TRIP - 4, 'float EMPTY\n~40 mm', fontsize=9, family='serif', va='top')
a.plot([30, 430], [FLOOR_T + FILL] * 2, ls='--', color='#0d47a1'); a.text(432, FLOOR_T + FILL, 'fill line\n~70 mm\n(~5.5 L)', fontsize=9, family='serif')
trap(a, 0, 0, R_BOT, R_TOP, R_H, fill=False, ec=BOX, lw=2.5)
trap(a, 0, T_Z, T_BOT, T_TOP, T_H, fill=False, ec='#263238', lw=2.5)
x_in0, x_in1 = FX0 + 8 - 8, FX1 - 8 + 8
hole0, hole1 = POT_CX - HOLE / 2, POT_CX + HOLE / 2
a.add_patch(Rectangle((x_in0, T_Z), hole0 - x_in0, FLOOR_T, color='#263238'))
a.add_patch(Rectangle((hole1, T_Z), x_in1 - hole1, FLOOR_T, color='#263238'))
a.annotate('hole in the 17 L floor\n(pot width here + 2 cm)', xy=(hole0 + 6, T_Z + 3), xytext=(-115, 196), fontsize=9, family='serif',
           arrowprops=dict(arrowstyle='->'), annotation_clip=False)

# platform: big lidded container upside down on its lid, flooded
a.add_patch(Rectangle((PX0, FLOOR_T), PLAT_L, LID_T, fc='#b0bec5', ec='k', lw=1))                     # lid + flange on the floor
a.add_patch(Rectangle((BX0, FLOOR_T + LID_T), BODY_L, PLAT_H - LID_T, fc='#eceff1', ec='k', lw=1.5, alpha=.55))   # body, clear
a.add_patch(Rectangle((BX0, FLOOR_T + FILL - 0), 0, 0))
a.add_patch(Rectangle((BX0 + 2, FLOOR_T + LID_T), BODY_L - 4, FILL - LID_T, color=WATER, alpha=.55, lw=0))      # water inside the platform
a.add_patch(Rectangle((BX0, PTOP - 4), BODY_L, 4, fc='#78909c', ec='k', lw=1))                         # top face
for xx in (BX0, BX1):                                                                                  # flood holes
    a.plot([xx], [FLOOR_T + LID_T + 12], 'o', color='k', ms=4)
a.plot([BX0 + 70, BX0 + 150, BX1 - 150, BX1 - 70], [FLOOR_T + LID_T + 12] * 4, 'o', color='k', ms=3, alpha=.0)
a.annotate('flood holes: 6 x 8 mm just above the lid,\nso the platform fills and can\'t float', xy=(BX0, FLOOR_T + LID_T + 12), xytext=(-115, 52),
           fontsize=9, family='serif', arrowprops=dict(arrowstyle='->'), annotation_clip=False)
a.text(BX0 + 12, PTOP - 18, 'pot platform ~330 x 230 x 110 (EST):\nyour big lidded container, upside down', fontsize=8.5, family='serif', va='top', bbox=dict(fc='white', ec='none', pad=1.5, alpha=.8))
a.annotate('lid flange: ~13 mm to each tank wall', xy=(PX0 + 2, FLOOR_T + 2), xytext=(-115, 10), fontsize=8.5, family='serif',
           arrowprops=dict(arrowstyle='->'), annotation_clip=False)

# pot
zb = PTOP
a.add_patch(Polygon([(POT_CX - POT_BASE / 2, zb), (POT_CX + POT_BASE / 2, zb), (POT_CX + POT_TOP / 2, zb + POT_H), (POT_CX - POT_TOP / 2, zb + POT_H)], fc=POT, ec='k', alpha=.85))
a.add_patch(Polygon([(POT_CX - POT_BASE / 2 + 8, zb + 10), (POT_CX + POT_BASE / 2 - 8, zb + 10), (POT_CX + POT_TOP / 2 - 8, zb + POT_H - 20), (POT_CX - POT_TOP / 2 + 8, zb + POT_H - 20)], fc=SOIL))
a.plot([POT_CX - 30, POT_CX - 40, POT_CX - 55], [zb + POT_H - 20, zb + POT_H + 40, zb + POT_H + 75], color='#2e7d32', lw=3)
a.plot([POT_CX + 10, POT_CX + 25, POT_CX + 45], [zb + POT_H - 20, zb + POT_H + 50, zb + POT_H + 85], color='#2e7d32', lw=3)
a.text(POT_CX, zb + POT_H / 2, 'pot\n(20 cm)', ha='center', color='w', fontsize=10, family='serif', fontweight='bold')
a.annotate('pot base ~40 mm above the water:\nno wicking. Drainage runs off the\nplatform top into the tank', xy=(POT_CX - 60, zb), xytext=(-115, 150), fontsize=9, family='serif',
           arrowprops=dict(arrowstyle='->'), annotation_clip=False)

# pump and float inside the platform, under the electronics end
ZP = FLOOR_T + LID_T
PUMPX = 290
a.add_patch(Rectangle((PUMPX - 22, ZP), 45, 30, fc='#37474f')); a.text(PUMPX, ZP + 15, 'pump', color='w', ha='center', va='center', fontsize=8, family='serif')
CUPX = 352
a.add_patch(Rectangle((CUPX - 18, ZP), 35, 35, fc='#cfd8dc', ec='k')); a.plot([CUPX, CUPX], [ZP + 35, ZP + 80], color='k', lw=2)
a.add_patch(Rectangle((CUPX - 8, ZP + 52), 16, 14, fc='#fff176', ec='k')); a.text(CUPX, ZP + 88, 'float on cup', fontsize=8, family='serif', ha='center')
a.add_patch(Circle((PUMPX, PTOP - 2), 0.1))
a.plot([PUMPX - 10, PUMPX - 10, PUMPX - 10, 268, 268, POT_CX + 50, POT_CX + 50],
       [ZP + 30, PTOP + 22, PTOP + 22, PTOP + 30, 340, 340, zb + POT_H - 15], color=TUBE, lw=3)
a.annotate('20 mm hole in the platform top: tube, wires,\nand the air gets out when it floods', xy=(PUMPX + 6, PTOP), xytext=(436, 130), fontsize=8.5, family='serif',
           arrowprops=dict(arrowstyle='->'), annotation_clip=False)
a.text(276, 338, 'tube and wires run up\nthe notch at the right\nedge of the pot hole', fontsize=8.5, family='serif', color=TUBE, ha='left', va='top')

# electronics
a.add_patch(FancyBboxPatch((280, T_Z + FLOOR_T + 8), 118, 70, boxstyle='round,pad=2', fc=EL, ec='k'))
a.text(339, T_Z + 50, 'electronics in a\nsmall lidded box:\nESP32, INA219,\npump driver, cell,\nDW01, fuse, DKARDU', ha='center', va='center', fontsize=8, family='serif')
a.plot([280, 268, 268, PUMPX + 8, PUMPX + 8], [T_Z + 30, T_Z + 30, 150, 150, ZP + 30], color=WIRE, lw=1.5, ls='--')
# lid piece and panel
lid_z = T_Z + T_H
a.add_patch(Rectangle((265, lid_z), 195, 10, fc='#78909c')); a.text(362, lid_z + 58, 'right part of the 17 L lid (cut), latched', ha='center', fontsize=9, family='serif')
a.add_patch(Rectangle((300, lid_z + 10), 120, 8, fc='#1a237e')); a.text(360, lid_z + 24, '5 V lid panel', ha='center', fontsize=9, family='serif', color='#1a237e')
a.annotate('', xy=(-25, 0), xytext=(-25, T_Z), arrowprops=dict(arrowstyle='<->')); a.text(-30, T_Z / 2 + 30, '~175\n(EST)', ha='right', va='center', fontsize=9, family='serif')
a.annotate('', xy=(-25, T_Z), xytext=(-25, T_Z + T_H), arrowprops=dict(arrowstyle='<->')); a.text(-30, T_Z + T_H / 2, '178', ha='right', va='center', fontsize=9, family='serif')
a.text(L / 2, -22, '28 L box = reservoir (bottom)      17 L box nested on top', ha='center', fontsize=10, family='serif')
a.text(-110, 300, 'Anker panel\nstrapped round\nthe 28 L box', fontsize=9, family='serif', color='#33691e')
a.set_xlim(-120, 600); a.set_ylim(-40, 440); a.set_aspect('equal'); a.axis('off')

# ---------- top view of the 17 L floor ----------
b.set_title('Top view of the 17 L box (lid piece removed)', family='serif', fontsize=13)
b.add_patch(Rectangle((0, 0), 460, 311, fill=False, ec=BOX, lw=2.5)); b.text(230, 318, '17 L box, outside 460 x 311', ha='center', fontsize=9, family='serif')
fy0, fw, fh = 30, FX1 - FX0, 251
b.add_patch(Rectangle((FX0, fy0), fw, fh, fill=False, ec='#263238', lw=1.5, ls='--')); b.text(FX0 + 3, fy0 + 4, 'inside floor ~356 x 251', fontsize=8, family='serif')
cy = fy0 + fh / 2
# platform below (dashed)
b.add_patch(Rectangle((PX0, cy - PLAT_D / 2), PLAT_L, PLAT_D, fill=False, ec='#78909c', lw=1.5, ls=(0, (4, 3))))
b.add_patch(Rectangle((hole0, cy - HOLE / 2), HOLE, HOLE, fc='#eceff1', ec='k', lw=2, hatch='..'))
b.add_patch(Rectangle((hole1, cy + 25), NOTCH_D, NOTCH_W, fc='#eceff1', ec='k', lw=2))
b.add_patch(Rectangle((POT_CX - POT_TOP / 2, cy - POT_TOP / 2), POT_TOP, POT_TOP, fill=False, ec=POT, lw=2.5))
b.add_patch(Rectangle((POT_CX - 75, cy - 75), 150, 150, fc=SOIL, alpha=.8))
b.text(POT_CX, cy, 'pot\n(rim 200 x 200)', ha='center', va='center', color='w', fontsize=10, family='serif', fontweight='bold')
b.text(hole0 - 6, fy0 + fh + 8, 'hole ~180 x 180 (EST)', fontsize=9, family='serif')
b.plot([260, 260], [0, 311], color='#d84315', lw=2, ls='-.'); b.text(262, 300, 'cut the lid here', color='#d84315', fontsize=9, family='serif', va='top')
b.add_patch(FancyBboxPatch((282, fy0 + 30), 118, 190, boxstyle='round,pad=2', fc=EL, ec='k'))
b.text(341, cy - 25, 'electronics\nbox\n~120 x 190\n(lidded food\ncontainer)', ha='center', va='center', fontsize=9, family='serif')
b.add_patch(Circle((PUMPX, cy + 45), 10, fc='none', ec=TUBE, lw=1.5, ls='--'))
b.annotate('notch 25 x 40 on the hole edge:\ntube, wires and refill funnel', xy=(hole1 + 12, cy + 55), xytext=(468, cy + 100), fontsize=8.5, family='serif', color=TUBE, arrowprops=dict(arrowstyle='->', color=TUBE), annotation_clip=False)
b.annotate('20 mm hole in the platform top\n(below the electronics box)', xy=(PUMPX + 8, cy + 38), xytext=(468, cy + 20), fontsize=8.5, family='serif', color=TUBE, arrowprops=dict(arrowstyle='->', color=TUBE), annotation_clip=False)
b.annotate('platform below (dashed): pump and\nfloat are inside it, under this end', xy=(PX1 - 2, cy - 70), xytext=(468, cy - 70), fontsize=8.5, family='serif', color='#37474f', arrowprops=dict(arrowstyle='->', color='#607d8b'), annotation_clip=False)
b.text(300, -30, 'The platform nearly fills the tank floor, so the pump and float sit inside it, under the electronics end.\nRefill through the notch with a small funnel: the water runs off the platform top into the tank.',
       ha='center', fontsize=9, family='serif')
b.set_xlim(-20, 620); b.set_ylim(-60, 340); b.set_aspect('equal'); b.axis('off')

fig.text(0.01, 0.01, 'EST = estimated from the photos: measure the pot (height, base, width at the top-box floor), the platform and the nesting depth before cutting.',
         fontsize=10, family='serif')
plt.tight_layout(rect=(0, 0.03, 1, 0.95))
plt.savefig('nested_shell_design.png', dpi=150)
print('ok')
