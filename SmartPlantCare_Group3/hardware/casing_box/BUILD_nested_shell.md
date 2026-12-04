
# Building the shell

pot01 sits in two clear Sterilite Ultra Latch boxes from Canadian Tire, one nested in the other. The pot stands on a big plastic container turned upside down, which holds the pump and the float switch:

- 28 L box (460 x 311 x 292 mm outside, floor inside about 356 x 251 mm) at the bottom, no lid. This is the water tank. About 5.5 L of water also keeps the whole thing from tipping.
- Pot platform: a big clear lidded container (about 330 x 230 x 110 mm, measure yours) turned upside down with its lid flange on the tank floor. The flat base is the top, and the pot stands on it. It almost fills the tank floor (about 13 mm free at each end), so the pump and the float switch go inside it. It has flood holes, so it fills with water.
- 17 L box (460 x 311 x 178 mm) sinks into the 28 L box. There's a hole in its floor at the left end for the pot, and the electronics container sits on the right part of the floor. The right part of its lid stays on over the electronics and holds the small 5 V panel.

The boxes have the same footprint and slanted walls, so the 17 L box sinks in until its floor is about 175 mm above the table (measure it before cutting anything). The pot goes through the hole and stands on the platform, so the top box doesn't carry any weight. The platform top is about 115 mm above the table, which leaves about 60 mm under the 17 L floor. A platform taller than about 160 mm would touch it. The whole thing is about 360 mm tall. The sizes are in `sterilite_geometry.py`, and `draw_nested.py` draws `nested_shell_design.png` from them, so change them there if your parts are different.

The platform has to flood. Sealed, it would push out about 5.3 L of the 6.3 L the tank holds at the fill line and lift about 5 kg, so the pot would float up and there would be almost no water left to use. With holes it fills, only its plastic takes up room, and the numbers below hold.

We kept it cheap: no holes in the box walls and no glue or tape. Water from the pot runs off the platform top back into the tank, the tube and wires go up through the platform top and the notch beside the pot, and everything is held with zip ties through holes melted with the soldering iron.

## Parts

Bought: the two Sterilite boxes, the 5 V 2 W lid panel, 3 m of 6 mm silicone tube, micro-USB cables. We already had the hook-and-loop strap, a USB-A to USB-C cable and the DW01 boards and fuses.

From home: the big lidded container for the platform (about 330 x 230 x 110 mm, replaces the pot stand), a lidded food container about 120 x 190 mm for the electronics, a small cup 30 to 40 mm tall, a small funnel, a strip of rubber shelf liner or some tape, zip ties, a soldering iron, a knife, a ruler and potting soil.

## Steps

### Platform

1. Put the lid on the container and turn it upside down, with the lid flange on the 28 L floor and the flat base on top. Centre it on the floor.
2. Melt six holes about 8 mm wide through the walls, spread around, about 12 mm above the lid. Water comes in through these.
3. Melt one 20 mm hole in the top face at the right end, about 105 mm from the right end and about 45 mm back from the middle line. The tube and wires come out here, and the air escapes through it when the platform floods.
4. Fill the tank to the 70 mm line with the platform in it. Water must rise inside the platform and the platform must stay down. If it lifts, add holes.

### Pump and float switch (inside the platform)

The float switch is the vertical kind, so it stands on the lid next to the pump and needs no hole in a wall.

1. Take the container body off the lid, so you can reach the inside. Stand the pump (about 30 mm tall) on the lid at the right end, under where the 20 mm hole will be.
2. Turn the cup upside down, melt a hole in its base and fit the switch with the stem up. Melt a couple of holes in its side so it floods. Stand it next to the pump and zip-tie the cup to the pump.
3. The float's empty position should be about 40 mm above the tank floor, just above the pump top (the pump stands on the lid, so its top is about 36 mm up). If your pump is taller than 30 mm, raise the cup to match.
4. Thread the tube and the pump and float wires up through the 20 mm hole, then lower the body over the lid and latch it.
5. Check with BenchTest command `f` (up = water OK, down = empty). If it's backwards, flip the float.

### Measure

Before cutting, measure the pot, the height of the 17 L floor when nested (about 175 mm), and the pot's width at that height with the pot on the platform. The hole is that width plus 2 cm (about 180 x 180 mm). Also measure the platform (footprint, height, and how much room it leaves round it). Check the bottom of the pot is at least 30 mm above the 70 mm fill line, so the soil can't soak up water from the tank. It should be about 40 mm.

### Pot on the platform

Stand the pot on the top of the platform at the left end, centred front to back, with its centre about 108 mm from the left end of the inside floor. There is no filter over the drain hole, so with a real plant soil could reach the pump; a piece of cloth over the hole would fix that. Put a strip of rubber shelf liner or a few bits of tape under the pot so it can't creep. The water that drains out of the pot runs off the platform top into the tank.

### Hole in the 17 L box

1. Mark the square hole on the left end of the 17 L floor, centred front to back, over the pot. Leave about 158 mm at the right end uncut for the electronics.
2. Mark a notch on the right edge of the hole, about 25 mm deep and 40 mm wide, about 45 mm back from the middle line. It sits above the 20 mm hole in the platform. The tube, the wires and the refill funnel go through it.
3. Melt a small hole at each corner, then cut between them with the knife using several light passes.
4. Round the corners (about 10 mm) because polypropylene cracks from sharp corners.
5. Lower the 17 L box over the pot. The pot shouldn't touch the edges and the floor shouldn't rest on the pot or the platform.

### Electronics and lid

1. Cut a small notch (about 12 x 12 mm) at the top of the food container on the side facing the pot, for the wires.
2. Melt pairs of 4 mm holes in its floor and zip-tie down the breadboard (ESP32, INA219, pump driver), the 18650 holder with the DW01 and fuse, and the DKARDU. Keep the DKARDU away from the cell.
3. Zip-tie the container to the right end of the 17 L floor.
4. Cut the 17 L lid at about 260 mm from the left end. The right part goes back on over the electronics, latched at the right end. We don't use the left part.
5. Zip-tie the 120 x 120 mm lid panel onto the right part of the lid. Its wires go into the container notch and through the 1N5819 (stripe towards the DKARDU) to the DKARDU input.

### Tube and wires

1. Run the tube from the pump up through the 20 mm hole, along the platform top (there's about 60 mm of room under the 17 L floor), up through the notch beside the pot and to the drip point on the soil. Hold it with a zip tie. The outlet is above the tank so it can't siphon.
2. Run the pump and float wires the same way into the container notch, with a drip loop below the notch. Leave enough slack to lift the top box out when you need to reach the pump.
3. Push the moisture sensor into the soil up to its line and run its wires to the notch as well.

### Solar panel

The Anker panel is strapped round three sides of the shell: two segments face the window along the long side and one goes on each short end. Its top edge is level with the top edge of the 17 L box. Strap it on. Its USB-C cable goes into the container to the DKARDU.

### Water and leak test (electronics off)

Mark the fill line (70 mm) and the empty line (40 mm) on the outside of the tank. Fill to the 70 mm line (about 5.5 L, of which about 2.3 L can be used before the float trips, so 5 to 6 days at 400 mL a day). Check the platform has flooded and stays down. Run the pump from 5 V for a few seconds at a time: the water should reach the pot and the water that drains out should run off the platform top back into the tank, without anything outside the tank getting wet. The lift is about 0.35 m, so calibrate the pump with the tube in place. Check the float switch changes at the empty line. Refill through the notch with the funnel: pour slowly, the water runs off the platform top into the tank. Keep a rag nearby, since a spill lands on the 17 L floor.

## Checklist

- [ ] platform floods through its holes and stays down at the 70 mm fill line
- [ ] pot steady on the platform, at least 30 mm above the fill line, hole doesn't touch it
- [ ] pump and float switch inside the platform, tube and wires out through the 20 mm hole and the notch
- [ ] float switch reads the right way round
- [ ] electronics tied down, wires through the notch with drip loops, lid panel wired through the diode
- [ ] no leaks, pump reaches the pot, flow measured in place
- [ ] Anker panel strapped on facing the window
