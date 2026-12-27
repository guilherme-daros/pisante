"""Places the parts of pedal.net on a new board. Run with KiCad's own Python:

    python make_board.py place <pedal.net> <footprints directory> <pedal.kicad_pcb> <pedal.dsn>
    python make_board.py finish <pedal.kicad_pcb> <pedal.ses>      imports the routes and fills the ground planes

`place` starts from nothing and overwrites edits made in KiCad.
"""
import re
import sys

import pcbnew

W, HT = 100.0, 85.0
OX, OY = 50.0, 50.0

# ref: (x, y, rotation) of pin 1 (A1: its centre, with the USB socket at the board edge), in mm from the board's top left corner.
PLACE = {
    "A1": (50, 27.2, 0),
    # connectors on the edges
    "J1": (83.2, 24, 0), "J2": (16.8, 42.2, 180), "J3": (15, 13.7, 270), "J4": (20, 80, 0),
    # power
    "D1": (18.2, 18.5, 180), "C1": (23, 12.5, 0), "C2": (21.5, 18.5, 0), "U2": (23, 6, 0), "C3": (31, 12.5, 0),
    "C4": (30, 18.5, 0), "D2": (36.2, 22, 180),
    # relay and driver
    "K1": (80, 3.5, 0), "D3": (89, 3, 270), "Q1": (92.5, 11, 0), "R12": (88.5, 15.5, 0), "R13": (88.5, 18.8, 0),
    # guitar input
    "R5": (64, 2.5, 0), "R6": (64, 5.6, 0), "R4": (64, 8.7, 0), "R7": (64, 11.8, 0), "R8": (64, 14.9, 0),
    "C8": (75.5, 3, 270), "C10": (75.5, 11, 270), "RV3": (69.9, 21, 0), "U1": (63.6, 26, 0), "C9": (64.5, 37.2, 0),
    "C6": (64.5, 40.4, 0), "C11": (64.5, 43.6, 0),
    # output filter
    "R11": (64, 47, 0), "R10": (64, 50.2, 0), "R9": (64, 53.4, 0), "C13": (75, 44, 0), "C14": (75, 47.05, 0),
    "C12": (75, 50.1, 0), "C15": (77, 55.15, 0), "RV4": (93, 47.5, 0),
    # analogue supply and mid-supply reference
    "R2": (85, 52.5, 0), "R3": (85, 55.7, 0), "C7": (88, 61, 0), "R1": (85, 66.5, 0), "C5": (88, 72, 0),
    # controls
    "RV1": (17.5, 62.5, 0), "C16": (14, 60, 270), "RV2": (67.5, 62.5, 0), "C17": (64, 60, 270),
    "D4": (48.73, 65.2, 0), "R14": (34, 65.2, 0), "SW1": (46.75, 71.75, 0),
    "H1": (4, 4, 0), "H2": (96, 4, 0), "H3": (4, 81, 0), "H4": (96, 81, 0),
}
LABELS = [("GUITAR IN", 88, 44.2, 1.2), ("AMP OUT", 10, 22.2, 1.2), ("KNOB A", 25, 73, 1.2), ("KNOB B", 75, 73, 1.2),
          ("PROGRAM", 50, 79.2, 1.2), ("FOOTSWITCH", 30.5, 79, 0.9), ("GAIN", 75.8, 20, 0.8), ("LEVEL", 83.4, 47, 0.8),
          ("9V, CENTRE -", 6, 15.4, 0.8), ("GUITAR PEDAL rev 1", 68, 82.5, 1.0)]
# Ground pads whose thermal spokes are blocked by neighbouring tracks: joined to the planes without a gap.
SOLID = {("RV2", "1")}
# Reference text moved away from pads and other text: ref: (x, y)
REFS = {"A1": (36, 3.1), "J1": (74.5, 35), "J2": (25.5, 34), "J3": (8.6, 7.7), "J4": (15.6, 80), "RV1": (25, 65),
        "RV2": (75, 65), "RV3": (75.8, 21.5), "RV4": (83.4, 48.6), "U2": (33, 5), "C1": (24.25, 8.4), "C3": (32.25, 8.4),
        "C5": (93.9, 72), "C7": (93.9, 61), "C15": (78.25, 59.1), "Q1": (93.8, 7.4), "D4": (54.6, 65.2)}

# No copper here (left, top, right, bottom): room for the radio of a Pico W, next to the gap its footprint has under the
# antenna. Raspberry Pi's own keep-out goes on to x = 71, where the output filter is.
ANTENNA = (29, 52.2, 62.2, 62.2)

# 3D models KiCad does not ship: footprint: (file in 3dmodels/, offset, rotation)
MODELS = {"Jack_6.35mm_Neutrik_NMJ4HFD2_Horizontal": ("Neutrik_NMJ4HFD2.step", (17.05, -8.115, 8.35), (180, 0, -90)),
          "Potentiometer_Alpha_RD901F-40-00D_Single_Vertical": ("Alpha_RD901F-40-00D.step", (0, 0, 0), (0, 0, 0))}


def at(x, y):
    return pcbnew.VECTOR2I(pcbnew.FromMM(OX + x), pcbnew.FromMM(OY + y))


def place(net_file, fp_dir, board_file, dsn_file):
    text = open(net_file, encoding="utf8").read()
    board = pcbnew.NewBoard(board_file)
    comps = {}
    for chunk in re.split(r"\(comp\s", text[text.index("(components"):text.index("(libparts")])[1:]:
        ref = re.search(r'\(ref "([^"]*)"', chunk)[1]
        comps[ref] = (re.search(r'\(value "([^"]*)"', chunk)[1], re.search(r'\(footprint "([^"]*)"', chunk)[1],
                      re.findall(r'\(tstamps "([^"]*)"', chunk)[-1].split()[0])
    pads = {}
    for chunk in re.split(r"\(net\s", text[text.index("(nets"):])[1:]:
        net = pcbnew.NETINFO_ITEM(board, re.search(r'\(name "([^"]*)"', chunk)[1])
        board.Add(net)
        for ref, pin in re.findall(r'\(ref "([^"]*)"\)\s*\(pin "([^"]*)"', chunk):
            pads[ref, pin] = net
    assert set(comps) == set(PLACE), set(comps) ^ set(PLACE)
    for ref, (x, y, rot) in PLACE.items():
        value, fpid, stamp = comps[ref]
        lib, name = fpid.split(":")
        fp = pcbnew.FootprintLoad(f"{fp_dir}/{lib}.pretty", name)
        fp.SetFPID(pcbnew.LIB_ID(lib, name))
        if name in MODELS:
            file, offset, rotation = MODELS[name]
            model = pcbnew.FP_3DMODEL()
            model.m_Filename = "${KIPRJMOD}/3dmodels/" + file
            model.m_Offset = pcbnew.VECTOR3D(*offset)
            model.m_Rotation = pcbnew.VECTOR3D(*rotation)
            fp.Models().clear()
            fp.Models().append(model)
        fp.SetReference(ref)
        fp.SetValue(value)
        fp.SetPath(pcbnew.KIID_PATH("/" + stamp))
        board.Add(fp)
        fp.SetPosition(at(x, y))
        fp.SetOrientationDegrees(rot)
        for pad in fp.Pads():
            if (ref, pad.GetNumber()) in pads:
                pad.SetNet(pads[ref, pad.GetNumber()])
            if (ref, pad.GetNumber()) in SOLID:
                pad.SetLocalZoneConnection(pcbnew.ZONE_CONNECTION_FULL)
        label = fp.Reference()
        label.SetTextSize(pcbnew.VECTOR2I(pcbnew.FromMM(0.9), pcbnew.FromMM(0.9)))
        label.SetTextThickness(pcbnew.FromMM(0.15))
        if ref in REFS:
            label.SetPosition(at(*REFS[ref]))
            label.SetTextAngleDegrees(0)
        elif ref[0] in "RCDK" and not ref.startswith("RV") or ref in ("U1", "SW1", "Q1"):
            label.SetPosition(fp.GetBoundingBox(False).GetCenter())
            label.SetTextAngleDegrees(0)
        if ref[0] == "H":
            label.SetVisible(False)
    area = pcbnew.ZONE(board)
    area.SetIsRuleArea(True)
    area.SetZoneName("Antenna")
    area.SetDoNotAllowTracks(True)
    area.SetDoNotAllowVias(True)
    area.SetDoNotAllowZoneFills(True)
    area.SetDoNotAllowPads(False)
    area.SetDoNotAllowFootprints(False)
    area.SetLayerSet(pcbnew.LSET.AllCuMask(2))
    outline = pcbnew.SHAPE_LINE_CHAIN()
    left, top, right, bottom = ANTENNA
    for x, y in ((left, top), (right, top), (right, bottom), (left, bottom)):
        outline.Append(at(x, y))
    outline.SetClosed(True)
    area.AddPolygon(outline)
    board.Add(area)
    corners = [(0, 0), (W, 0), (W, HT), (0, HT)]
    for a, b in zip(corners, corners[1:] + corners[:1]):
        line = pcbnew.PCB_SHAPE(board, pcbnew.SHAPE_T_SEGMENT)
        line.SetLayer(pcbnew.Edge_Cuts)
        line.SetWidth(pcbnew.FromMM(0.1))
        line.SetStart(at(*a))
        line.SetEnd(at(*b))
        board.Add(line)
    for string, x, y, size in LABELS:
        t = pcbnew.PCB_TEXT(board)
        t.SetText(string)
        t.SetPosition(at(x, y))
        t.SetLayer(pcbnew.F_SilkS)
        t.SetTextSize(pcbnew.VECTOR2I(pcbnew.FromMM(size), pcbnew.FromMM(size)))
        t.SetTextThickness(pcbnew.FromMM(max(0.12, size * 0.15)))
        board.Add(t)
    pcbnew.SaveBoard(board_file, board)
    print("DSN", pcbnew.ExportSpecctraDSN(board, dsn_file))
    # Ground belongs to the planes: without its net the router treats those pads as obstacles only.
    dsn = open(dsn_file, encoding="utf8").read()
    dsn, nets = re.subn(r"\(net GND\s*\(pins[^)]*\)\s*\)", "", dsn)
    dsn, classes = re.subn(r"\(class (\S+?),Default ", r"(class \1 ", dsn)
    dsn = re.sub(r"\(class GND GND", "(class GND", dsn)
    assert nets == 1 and classes == 2
    open(dsn_file, "w", encoding="utf8").write(dsn)


def finish(board_file, ses_file):
    board = pcbnew.LoadBoard(board_file)
    print("SES", pcbnew.ImportSpecctraSES(board, ses_file))
    for layer in (pcbnew.F_Cu, pcbnew.B_Cu):
        zone = pcbnew.ZONE(board)
        zone.SetLayer(layer)
        zone.SetNet(board.FindNet("GND"))
        outline = pcbnew.SHAPE_LINE_CHAIN()
        for x, y in ((0.5, 0.5), (W - 0.5, 0.5), (W - 0.5, HT - 0.5), (0.5, HT - 0.5)):
            outline.Append(at(x, y))
        outline.SetClosed(True)
        zone.AddPolygon(outline)
        zone.SetLocalClearance(pcbnew.FromMM(0.3))
        zone.SetMinThickness(pcbnew.FromMM(0.25))
        zone.SetThermalReliefGap(pcbnew.FromMM(0.4))
        zone.SetThermalReliefSpokeWidth(pcbnew.FromMM(0.5))
        board.Add(zone)
    pcbnew.ZONE_FILLER(board).Fill(board.Zones())
    pcbnew.SaveBoard(board_file, board)
    print("tracks", len(board.GetTracks()))


{"place": place, "finish": finish}[sys.argv[1]](*sys.argv[2:])
