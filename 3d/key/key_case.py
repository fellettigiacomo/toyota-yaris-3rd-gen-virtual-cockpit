#!/usr/bin/env python3
"""Case for the Bluetooth key (remote/): two snap-on shells, a separator and a reset lever.

    pip install cadquery
    python key_case.py            # writes the 3MF and STEP files next to this one

Every size is in Params, in millimetres. Axes, with the key closed on the table:

    x  along the battery, the key ring's cord at x < 0, the battery's wires at x > 32
    y  from the USB-C side (front) to the antenna's side (back)
    z  up; 0 is the outside of the bottom shell

The origin is the battery's front left corner. On the board, u is the distance from
its long edge on the reset button's side and v the distance from its USB-C edge.
"""
from dataclasses import dataclass
from pathlib import Path
import sys
import zipfile

import cadquery as cq


@dataclass
class Params:
    # -- to be checked with a caliper before printing ---------------------------------
    bat_l: float = 32.0         # battery, largest: length, without the wires
    bat_w: float = 20.5         # ... width
    bat_t: float = 5.3          # ... thickness
    pcb_l: float = 20.95        # board: USB-C edge to antenna edge
    pcb_w: float = 17.78        # ... width
    pcb_t: float = 1.25         # ... thickness of the bare board
    usb_top: float = 4.46       # ... from its back to the top of the USB-C shell
    usb_out: float = 1.53       # ... how far the USB-C sticks out of the edge
    switch_h: float = 0.73      # reset button's height above the board (0.53 in KiCad)

    # -- the rest of the board, from Seeed's 3D model ---------------------------------
    usb_w: float = 8.94
    usb_h: float = 3.20
    usb_u: float = 8.88         # centre
    reset_u: float = 3.17
    reset_v: float = 1.87
    led_u: float = 14.60        # both LEDs
    led_charge_v: float = 0.63
    led_status_v: float = 2.79
    ant_u: float = 7.08         # centre
    ant_l: float = 3.20
    ant_v0: float = 19.08       # its inner edge; the outer one is at 20.68

    # -- walls and room inside --------------------------------------------------------
    wall: float = 1.2
    face: float = 1.0           # bottom and top
    face_usb: float = 0.8       # top, just over the USB-C
    swell: float = 0.4          # free above the battery
    plate: float = 0.6          # the separator between the battery and the board
    wires: float = 1.2          # solder, tape and wires between separator and board
    ant_gap: float = 1.0        # antenna to battery, seen from above: each mm is a mm of width
    lead_gap: float = 2.0       # past the battery's end, for its wires to turn up
    bat_play: float = 0.25
    pcb_play: float = 0.2

    # -- outside ----------------------------------------------------------------------
    corner_r: float = 2.4
    bottom_c: float = 0.9       # 45 degree part of the bottom edges, which lie on the bed
    bottom_r: float = 1.6       # ... and the rounding above it
    top_c: float = 0.5          # the same for the top edges: more, and nothing is left of the
    top_r: float = 1.4          # bottom shell's wall around the cord
    back_c: float = 3.0         # the bottom edge under the antenna, where there is no battery

    # -- shells -----------------------------------------------------------------------
    layer: float = 0.2          # layer height: what gets bridged is put on a layer
    seam: float = 3.2           # where the shells meet, above the board's back
    lip_t: float = 1.0
    lip_play: float = 0.12
    snap: float = 0.55          # how far the ridges stick out of the lip
    snap_play: float = 0.10

    # -- USB-C niche ------------------------------------------------------------------
    niche_w: float = 13.0
    niche_floor: float = 0.6    # between niche and battery; above, the niche is open
    usb_play: float = 0.22

    # -- key ring ---------------------------------------------------------------------
    # It hangs on a cord. The windows are too small for the metal ring itself on purpose:
    # rigid and held by its rim it would be a lever, with the battery under its short end.
    ring_post: float = 4.0      # the corner post the cord goes around, inside the bottom shell's wall
    ring_w: float = 4.2         # each of the two windows
    ring_h: float = 2.8         # ... low enough for a 2 to 2.5 mm cord to keep the shells together
    ring_floor: float = 1.8     # between the cord and the battery

    # -- light ------------------------------------------------------------------------
    led_hole: float = 1.9       # a piece of clear 1.75 mm filament fits in as a light pipe

    # -- reset lever ------------------------------------------------------------------
    lever_t: float = 1.2
    slot_w: float = 1.6         # thinner than any euro coin
    recess: float = 0.5         # the lever's head below the top face
    lever_gap: float = 0.10     # free before it touches the button
    roof_gap: float = 0.20      # free above it, so that a thumb on the case does not press it
    press: float = 0.25         # what the button is pushed in at most, then the stop

    # -- derived ----------------------------------------------------------------------
    @property
    def z_free(s): return s.face + s.bat_t + s.swell
    @property
    def z_board(s): return s.z_free + s.plate + s.wires
    @property
    def z_pcb(s): return s.z_board + s.pcb_t
    @property
    def z_usb(s): return s.z_board + s.usb_top - s.usb_h / 2
    @property
    def height(s): return round(s.z_board + s.usb_top + 0.14 + s.face_usb, 2)
    @property
    def seam_z(s): return s.z_board + s.seam
    @property
    def z_roof(s): return s.height - s.face
    @property
    def z_floor(s):             # underside of what the top shell has over the battery
        return round(s.height - int((s.height - s.z_free) / s.layer + 1e-6) * s.layer, 2)
    @property
    def z_ring(s): return s.z_floor + s.ring_floor
    @property
    def z_niche(s): return s.z_floor + s.niche_floor
    @property
    def y_board(s): return s.bat_w + s.ant_gap - s.ant_v0
    @property
    def xi0(s): return -s.bat_play
    @property
    def xi1(s): return s.bat_l + s.lead_gap
    @property
    def yi0(s): return -s.bat_play
    @property
    def yi1(s): return s.y_board + s.pcb_l + s.pcb_play
    @property
    def xo0(s): return s.xi0 - s.wall
    @property
    def xo1(s): return s.xi1 + s.wall
    @property
    def yo0(s): return s.yi0 - s.wall
    @property
    def yo1(s): return s.yi1 + s.wall
    @property
    def x_board(s): return s.xi1 - s.pcb_play       # the edge on the reset's side
    @property
    def size(s): return (s.xo1 - s.xo0, s.yo1 - s.yo0, s.height)
    @property
    def ring_x0(s): return s.xi0 + 0.15 + s.ring_post       # the windows, from the post to its far side
    @property
    def ring_x1(s): return s.ring_x0 + s.ring_w
    @property
    def mid_y(s): return (s.yo0 + s.yo1) / 2
    @property
    def niche_y(s): return s.y_board - s.usb_out + 0.13     # its end wall, just behind the USB-C's rim
    @property
    def wall_y(s): return s.y_board - 0.15                  # the same wall, inside

    def x(s, u): return s.x_board - u
    def y(s, v): return s.y_board + v


def box(x0, x1, y0, y1, z0, z1):
    return cq.Workplane("XY").box(x1 - x0, y1 - y0, z1 - z0, centered=False).translate((x0, y0, z0))


def prism(plane, pts, a, b):
    """A polygon drawn on XZ or YZ, from a to b along the third axis."""
    if plane == "YZ":
        return cq.Workplane("YZ", origin=(a, 0, 0)).polyline(pts).close().extrude(b - a)
    return cq.Workplane("XZ", origin=(0, a, 0)).polyline(pts).close().extrude(a - b)


def funnel(x, depth, yc, zc, w, h, more):
    """A window's edge softened from outside: w x h inside, wider by more on each side at x."""
    def rim(x, w, h, r):
        return (cq.Workplane("YZ", origin=(x, yc, zc)).rect(w, h).extrude(1).edges("|X").fillet(r)
                .faces("<X").wires().val())
    return cq.Workplane(cq.Solid.makeLoft([rim(x, w + 2 * more, h + 2 * more, 1 + more), rim(x + depth, w, h, 1)]))


def outside(p):
    def level(z): return cq.selectors.BoxSelector((-99, -99, z - .01), (99, 99, z + .01))
    s = (box(p.xo0, p.xo1, p.yo0, p.yo1, 0, p.height).edges("|Z").fillet(p.corner_r)
         .faces("<Z").chamfer(p.bottom_c).faces(">Z").chamfer(p.top_c))
    s = s.edges(level(p.bottom_c)).fillet(p.bottom_r).edges(level(p.height - p.top_c)).fillet(p.top_r)
    c = p.back_c
    side = (cq.Workplane("YZ", origin=(-50, 0, 0))
            .polyline([(p.yo0 - 1, 0), (p.yo1 - c, 0), (p.yo1, c), (p.yo1, 50), (p.yo0 - 1, 50)]).close().extrude(120))
    side = side.edges(cq.selectors.BoxSelector((-99, p.yo1 - .01, c - .01), (99, p.yo1 + .01, c + .01))).fillet(3.0)
    return s.intersect(side)


def ridge(p, grow=0.0):
    """Section of the snap ridge: distance from the lip's face, z. Steep towards the top."""
    g, z = grow, p.seam_z - 1.8
    return [(-0.3, z - g), (0, z - g), (p.snap + g / 2, z + .5 - g), (p.snap + g / 2, z + .7 + g),
            (0, z + 1.05 + g), (-0.3, z + 1.05 + g)]


def snaps(p, grow=0.0):
    q, out = p.lip_play, None
    def add(plane, c, length, at, sg):
        nonlocal out
        l = length / 2 + grow
        r = prism(plane, [(at + sg * (d - q), z) for d, z in ridge(p, grow)], c - l, c + l)
        out = r if out is None else out.union(r)
    add("YZ", 8.0, 10.0, p.yi1, 1)                          # back
    add("XZ", p.mid_y, 10.0, p.xi1, 1)                      # right
    add("XZ", frame_end(p) + 4.9, 7.5, p.xi0, -1)                         # left
    add("YZ", (frame_end(p) + niche_x(p)[0] - 1.2) / 2, 3.4, p.yi0, -1)     # front, a short one
    return out


def niche_x(p):
    c = p.x(p.usb_u)
    return c - p.niche_w / 2, c + p.niche_w / 2


def frame_end(p): return p.ring_x1 + 1.4


def ring_frame(p, grow=0.0):
    """The corner where the bottom shell's walls go up to the top, around the cord."""
    e = frame_end(p) + grow
    z0, z1 = p.seam_z - 1, p.height + 1
    return (box(p.xo0 - 1, p.xi0 + grow, p.yo0 - 1, e, z0, z1)
            .union(box(p.xo0 - 1, e, p.yo0 - 1, p.yi0 + grow, z0, z1)))


def flip(s):
    """Mirrored across the corner's diagonal: x and y change places."""
    return s.mirror((1, -1, 0), (0, 0, 0))


def bottom(p):
    n0, n1 = niche_x(p)
    out = outside(p)
    s = out.intersect(box(-50, 50, -50, 50, -1, p.seam_z).union(ring_frame(p)))
    cav = box(p.xi0, p.xi1, p.yi0, p.yi1, p.face, 50).edges("|Z").fillet(0.6)
    # follows the cut edge at the back, one wall away from it
    k = p.yo1 - p.back_c - p.wall * 2 ** .5
    cav = cav.cut(prism("YZ", [(k, 0), (k + 6, 0), (k + 6, 6)], -50, 50))
    s = s.cut(cav)
    # the opening for the top shell's niche
    s = s.cut(box(n0 - p.wall - .12, n1 + p.wall - .12, p.yo0 - 1, p.yi0 + .01, p.z_floor - .2, 50))

    # what the board rests on: around the battery, never on it. None under the antenna
    a0, a1 = p.x(p.ant_u + p.ant_l / 2) - 1.2, p.x(p.ant_u - p.ant_l / 2) + 1.2
    yb = p.bat_w + p.bat_play
    px0, px1 = p.bat_l + p.bat_play, p.xi1 - 0.5            # 0.5 off the wall, which has to bend
    rest = (box(px0, px1, p.yi0 - .5, 5.5, p.face - .5, p.z_board)
            .union(box(px0, px1, 17.8, p.yi1 + .5, p.face - .5, p.z_board))
            .union(box(a1, px1, yb, p.yi1 + .5, p.face - .5, p.z_board))
            .union(box(p.x(p.pcb_w) - 0.4, a0, yb, p.yi1 + .5, p.face - .5, p.z_board)))
    rest = rest.edges("|Z").fillet(0.35).faces(">Z").edges().chamfer(0.2)
    rest = rest.cut(box(-50, 50, -50, p.y_board, p.z_free - .3, 50))       # room for the niche's side
    # the battery's stop in the corner by the ring
    rest = rest.union(box(p.xi0 - .5, 0.9, yb, p.yi1 + .5, p.face - .5, 6.0))
    s = s.union(rest.intersect(out))

    # a window on either side of the corner post, for the key ring's cord. With the cord in,
    # the shells cannot come apart
    z0 = p.z_ring
    yc = (p.ring_x0 + p.ring_x1) / 2
    win = (box(p.xo0 - 1, p.xi0 + 1, p.ring_x0, p.ring_x1, z0, z0 + p.ring_h).edges("|X").fillet(1.0)
           .union(funnel(p.xo0 - .01, .7, yc, z0 + p.ring_h / 2, p.ring_w, p.ring_h, .7)))
    s = s.cut(win).cut(flip(win))

    s = s.cut(snaps(p, p.snap_play))
    # a small lead-in for the lip
    lead = (cq.Workplane("XY", origin=(0, 0, p.seam_z - 0.3))
            .rect(p.xi1 - p.xi0, p.yi1 - p.yi0).workplane(offset=0.3)
            .rect(p.xi1 - p.xi0 + .5, p.yi1 - p.yi0 + .5).loft(combine=True)
            .translate(((p.xi0 + p.xi1) / 2, (p.yi0 + p.yi1) / 2, 0)))
    s = s.cut(lead.cut(ring_frame(p)))
    return s


def lever_z(p):
    """z of the lever at rest: under the body, its top, how far the front end can go down."""
    top = p.z_roof - p.roof_gap
    foot_play, pivot = 0.15, 6.0
    ear = foot_play + p.press / (pivot - p.reset_v) * (pivot + 0.5) + (p.lever_gap - foot_play)
    return top - 1.3, top, ear


def separator(p):
    """Lies on the battery, under the board: solder and wires never meet the battery. The
    raised part, a little lower than the wires' room, takes the push if the case is pressed."""
    x0, x1 = frame_end(p) + 0.4, p.bat_l - 0.4
    y0, y1 = p.wall_y + 0.25, p.bat_w
    z0, z1 = p.z_free, p.z_free + p.plate
    s = box(x0, x1, y0, y1, z0, z1).edges("|Z").fillet(1.5)
    # raised where the board's back is empty; the notch is for the BAT pads and their wires
    up = box(p.x(p.pcb_w) + 2.4, p.x(3.4), p.y(4.2), p.y(16.6), z1 - .1, p.z_board - .1)
    up = up.cut(box(p.x(8.0), 50, p.y(5.8), p.y(15.0), 0, 50).edges("|Z").fillet(1.0))
    return s.union(up)


LEVER_U = 2.90      # its middle; the button is at 3.17
SLOT_V = (0.9, 6.0)


def lever(p, longer=0.0, notches=0):
    """Printed on its side. longer: added to the nub that pushes the button."""
    z0, z1, _ = lever_z(p)
    head = p.height - p.recess
    nub = p.z_pcb + p.switch_h + p.lever_gap - longer
    foot = p.z_pcb + 0.15
    n0, n1, zb = p.reset_v - .6, p.reset_v + .6, z0 - .9
    pts = [(-.62, z0), (n0, z0), (n0, nub), (n1, nub), (n1, z0 - .4), (3.4, z0 - .4), (3.6, zb), (5.5, zb), (5.5, foot), (6.5, foot), (6.5, z1),
           (SLOT_V[1] - .2, z1), (SLOT_V[1] - .2, head), (SLOT_V[0] + .2, head), (SLOT_V[0] + .2, z1), (-.62, z1)]
    x = p.x(LEVER_U)
    s = prism("YZ", [(p.y(v), z) for v, z in pts], x - p.lever_t / 2, x + p.lever_t / 2)
    for i in range(notches):            # which one it is: notches on the underside
        c = p.y(3.72 + i * .5)
        s = s.cut(box(x - 2, x + 2, c - .02, c + .22, zb - 1, zb + .5))
    return s


def top(p):
    n0, n1 = niche_x(p)
    H, zr, out = p.height, p.z_roof, outside(p)
    s = out.intersect(box(-50, 50, -50, 50, p.seam_z, 50))
    s = s.cut(box(p.xi0, p.xi1, p.yi0, p.yi1, 0, zr).edges("|Z").fillet(0.5))

    # lip inside the bottom shell's walls; it also keeps the board down on its rests
    q, t = p.lip_play, p.lip_t
    zl = p.z_pcb + 0.15
    lip = (box(p.xi0 + q, p.xi1 - q, p.yi0 + q, p.yi1 - q, zl, zr + .2).edges("|Z").fillet(0.5)
           .cut(box(p.xi0 + q + t, p.xi1 - q - t, p.yi0 + q + t, p.yi1 - q - t, 0, zr)))
    lip = lip.faces("<Z").edges().chamfer(0.2)
    band = box(p.xi0 - .5, p.xi1 + .5, p.yi0 - .5, p.yi1 + .5, p.seam_z + 0.1, zr + .2).intersect(out)
    # closes the play between lip and wall above the seam
    lip = lip.union(band.cut(box(p.xi0 + q + .1, p.xi1 - q - .1, p.yi0 + q + .1, p.yi1 - q - .1, 0, 50)))
    lip = lip.cut(box(p.x(p.pcb_w) - .3, p.x(3.0), p.y(17.6), p.yi1 + q, 0, zr))       # microphone, antenna, capacitors
    s = s.union(lip).union(snaps(p).intersect(box(-50, 50, -50, 50, 0, zr)))

    # USB-C niche: open towards the top, its end wall is what holds the front of the board
    ww = p.wall - 0.03
    z_n = p.z_niche
    blk = (box(n0 - ww, n1 + ww - .09, p.yo0, p.wall_y, p.z_floor, H)
           .edges("<Z and >Y").chamfer(0.3).intersect(out))              # no edge towards the battery
    s = s.union(blk)
    nv = box(n0, n1, p.yo0 - 1, p.niche_y, z_n, H + 1)
    nv = nv.edges("|Y and <Z").chamfer(1.0)
    s = s.cut(nv)
    for sg, xe in ((-1, n0), (1, n1)):
        s = s.cut(prism("XZ", [(xe - sg, H + .01), (xe, H - .5), (xe + sg * .5, H + .01)], p.yo0 - 1, p.niche_y))
        s = s.cut(cq.Workplane("XY", origin=(0, 0, z_n + 1.0)).polyline(
            [(xe - sg, p.yo0 - .01), (xe + sg * .5, p.yo0 - .01), (xe, p.yo0 + .5)]).close().extrude(20))
    uc, k = p.x(p.usb_u), p.usb_play
    hole = (box(uc - p.usb_w / 2 - k, uc + p.usb_w / 2 + k, p.yo0, p.wall_y + .01,
                p.z_usb - p.usb_h / 2 - k, p.z_usb + p.usb_h / 2 + .14).edges("|Y").fillet(1.4))
    s = s.cut(hole)
    s = s.cut(box(uc - p.usb_w / 2 - .25, uc + p.usb_w / 2 + .25, p.niche_y + .01, p.y(7.9), 0, H - p.face_usb)
              .intersect(box(-50, 50, p.wall_y, 50, zr - .01, 50)))

    # sides and stops of the board
    xl = p.x(p.pcb_w)
    s = s.union(box(xl - 1.2, xl - p.pcb_play, p.y(2.0), p.y(18.0), p.z_board + .3, zr + .2))
    s = s.union(box(xl - 1.2, xl + 1.1, p.y(2.0), p.y(18.0), zl, zr + .2))

    # light: one well for each LED, a wall between them down to just above the lights
    lx = p.x(p.led_u) - 0.4
    y1, y2 = p.y(p.led_charge_v - .18), p.y(p.led_status_v + .26)
    s = s.union(box(lx - 1.65, lx + 1.43, p.wall_y - .1, y2 + 1.55, p.z_board + 1.9, zr + .2))
    c = p.y((p.led_charge_v + .32 + p.led_status_v - .5) / 2)       # halfway between the two parts
    s = s.union(box(lx - 1.65, lx + 1.43, c - .3, c + .3, p.z_pcb + .42, zr))        # over the lights as the board slides in
    for y in (y1, y2):
        s = s.cut(cq.Workplane("XY", origin=(lx, y, p.z_pcb)).circle(p.led_hole / 2).extrude(9))
    # a flash next to the charge light
    bolt = [(.75, 1.95), (-1.35, -.4), (-.5, -.4), (-.75, -1.95), (1.35, .4), (.5, .4)]
    s = s.cut(cq.Workplane("XY", origin=(lx - 2.9, y1 + .5, H - 0.4)).polyline(bolt).close().extrude(1))

    # reset: a slot, the lever under it, and a pocket for the lever's front end that is its stop
    z0, z1, ear = lever_z(p)
    x, w = p.x(LEVER_U), p.slot_w / 2
    s = s.union(box(x + w, x + w + .9, p.wall_y - .1, p.y(8.0), zl, zr + .2))
    s = s.union(box(x - w - .5, x - w, p.y(3.0), p.y(6.6), p.z_board + 2.6, zr + .2))
    s = s.cut(box(x - w, x + w, p.y(SLOT_V[0]), p.y(SLOT_V[1]), zr - 1, H + 1).edges("|Z").fillet(.5))
    s = s.cut(box(x - w, x + w, p.wall_y - .65, p.wall_y + .01, z0 - ear, zr))

    # the cord: a room over the battery, with its own floor, and the post in its corner
    z0, xa, e = p.z_ring, p.xi0 + .15, p.ring_x1
    s = s.cut(ring_frame(p, .15))
    s = s.union(box(xa, e + 1.2, xa, e + 1.2, p.z_floor, zr + .2).edges("|Z and >X and >Y").fillet(3)
                .edges("|Z and <X and <Y").fillet(0.3).faces("<Z").edges(">X").chamfer(0.3))
    room = box(xa - 1, e, xa - 1, e, z0, zr).edges("|Z and >X and >Y").fillet(1.8)
    s = s.cut(room.cut(box(xa - 2, p.ring_x0, xa - 2, p.ring_x0, 0, 50).edges("|Z and >X and >Y").fillet(1.5)))
    # keeps the battery level, with the floor above and the niche's
    s = s.union(box(1.5, 7.5, p.bat_w - 5, p.bat_w - .5, p.z_floor, zr + .2).edges("|Z").fillet(1).faces("<Z").edges().chamfer(0.3))

    # where a screwdriver goes in to open it
    for bx in (box(5.5, 10.5, p.yo1 - .8, p.yo1 + 1, p.seam_z, p.seam_z + .8),
               box(p.xo1 - .8, p.xo1 + 1, p.mid_y - 2.5, p.mid_y + 2.5, p.seam_z, p.seam_z + .8)):
        s = s.cut(bx)
    return s


# The lever comes in four lengths, for the button's height that nobody is sure of
LEVERS = ((1, -0.10), (2, 0.0), (3, 0.10), (4, 0.20))


def build(p=None):
    p = p or Params()
    d = {"bottom": bottom(p), "top": top(p), "separator": separator(p)}
    for n, longer in LEVERS:
        d[f"lever-{n}"] = lever(p, longer, n)
    return d


def test_piece(p, whole):
    """The corner with USB-C, lights and reset, cut out of the top shell."""
    xl = p.x(p.pcb_w)
    return whole.intersect(box(xl - 1.2, 50, -50, p.y(9.0), 0, 50))


# -- laid out for the printer: no supports -----------------------------------------------
def on_bed(p, d):
    """Top shell upside down, levers on their side."""
    W = p.size[1]
    out = [("Bottom shell", d["bottom"].translate((-p.xo0, -p.yo0, 0))),
           ("Top shell", upside_down(p, d["top"]).translate((0, W + 6, 0)))]
    b = d["separator"].val().BoundingBox()
    out.append(("Separator", d["separator"].translate((p.size[0] + 15 - b.xmin, 2 - b.ymin, -b.zmin))))
    return out + levers_on_bed(p, d, p.size[0] + 6, 2)


def upside_down(p, s):
    s = s.rotate((0, 0, 0), (1, 0, 0), 180).translate((0, 0, p.height))
    b = s.val().BoundingBox()
    return s.translate((-b.xmin, -b.ymin, 0))


def levers_on_bed(p, d, x, y):
    out = []
    for n, _ in LEVERS:
        s = d[f"lever-{n}"].rotate((0, 0, 0), (0, 1, 0), 90)
        b = s.val().BoundingBox()
        out.append((f"Reset lever {n}", s.translate((x - b.xmin, y - b.ymin + (n - 1) * 11, -b.zmin))))
    return out


def write_3mf(path, items, title):
    objs, build_ = [], []
    for i, (name, s) in enumerate(items, 1):
        vs, ts = s.val().tessellate(0.01, 0.15)
        # one vertex per point, or the slicer sees open edges
        idx, uniq, remap = {}, [], []
        for v in vs:
            k = (round(v.x, 5), round(v.y, 5), round(v.z, 5))
            if k not in idx:
                idx[k] = len(uniq); uniq.append(k)
            remap.append(idx[k])
        tri = [tuple(remap[j] for j in t) for t in ts]
        tri = [t for t in tri if len(set(t)) == 3]
        objs.append(f'<object id="{i}" name="{name}" type="model"><mesh><vertices>'
                    + "".join(f'<vertex x="{x}" y="{y}" z="{z}"/>' for x, y, z in uniq) + "</vertices><triangles>"
                    + "".join(f'<triangle v1="{a}" v2="{b}" v3="{c}"/>' for a, b, c in tri)
                    + "</triangles></mesh></object>")
        build_.append(f'<item objectid="{i}"/>')
    model = ('<?xml version="1.0" encoding="UTF-8"?>\n<model unit="millimeter" xml:lang="en-US" '
             'xmlns="http://schemas.microsoft.com/3dmanufacturing/core/2015/02">'
             f'<metadata name="Title">{title}</metadata><resources>' + "".join(objs)
             + "</resources><build>" + "".join(build_) + "</build></model>")
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        def put(n, t): z.writestr(zipfile.ZipInfo(n, (2026, 1, 1, 0, 0, 0)), t, zipfile.ZIP_DEFLATED)
        put("[Content_Types].xml", '<?xml version="1.0" encoding="UTF-8"?>\n<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="model" ContentType="application/vnd.ms-package.3dmanufacturing-3dmodel+xml"/></Types>')
        put("_rels/.rels", '<?xml version="1.0" encoding="UTF-8"?>\n<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Target="/3D/3dmodel.model" Id="rel0" Type="http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel"/></Relationships>')
        put("3D/3dmodel.model", model)


def write_step(path, d):
    a = cq.Assembly(name="key_case")
    for name, s in d.items():
        a.add(s, name=name)
    a.export(str(path))


if __name__ == "__main__":
    here = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent
    p = Params()
    d = build(p)
    t = test_piece(p, d["top"])
    write_3mf(here / "key_case.3mf", on_bed(p, d), "Bluetooth key: case")
    tb = upside_down(p, t)
    write_3mf(here / "key_case_test.3mf", [("Test piece", tb)] + levers_on_bed(p, d, tb.val().BoundingBox().xmax + 6, 0),
              "Bluetooth key: test piece")
    write_step(here / "key_case.step", {k: v for k, v in d.items() if k in ("bottom", "top", "separator", "lever-2")})
    print("outside %.2f x %.2f x %.2f mm" % p.size)
    print("antenna to battery, seen from above: %.2f mm" % (p.y(p.ant_v0) - p.bat_w))
    for k, v in {**d, "test": t}.items():
        assert v.val().isValid() and v.solids().size() == 1, k
        print(f"{k:9s} {v.val().Volume() / 1000:.2f} cm3")
