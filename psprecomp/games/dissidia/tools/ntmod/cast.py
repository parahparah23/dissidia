"""Dissidia NT model recipes for the 012 cast, generated from `python -m ntmod.survey <code>` drafts (11 Dec) and tuned by
eye with tools/part_shots.py. Data only (nt_mod.py reads the folders without numpy); ntmod.build adds NT_RIG."""

CAST = {}

CAST['eht110'] = {'name': 'Laguna',
 'package': 'character/p_eht110_1p1c/p_eht110_1p1c.gmpk',
 'g1m': {'skeleton': 0, 'body': 1, 'extra': [2]},
 'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
 'double_sided': [24, 25, 26],
 'drop': [16, 21, 23, 27, 200],
 'hair': {'texture': 36, 'tint': [0.195, 0.143, 0.105]},
 'face': {'texture': 32, 'part': 13, 'keep': []},
 'lashes': [],
 'lids': {'caps': [20, 22], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
 'tags': {},
 'rebind': {},
 'cape': {'parts': [19], 'chain': [], 'top': 0.15},
 'mod': {'folder': 'laguna-nt',
         'code': 'eht110',
         'display': 'Laguna: Dissidia NT model',
         'models': ['obj/p_eht110_1p.gmo',
                    'obj/p_eht110_1p_a.gmo',
                    'obj/p_eht110_1p_w.gmo',
                    'obj/p_eht110_2p.gmo',
                    'obj/p_eht110_2p_a.gmo',
                    'obj/p_eht110_3p.gmo',
                    'obj/p_eht110_3p_a.gmo']},
 'rig': 'models/p_eht110_1p.gmo',
 'tex': 4096,
 'skin': 'nt',
 'weapons': None}

CAST['eht200'] = {'name': 'Ultimecia',
 'package': 'character/p_eht200_1p1c/p_eht200_1p1c.gmpk',
 'g1m': {'skeleton': 0, 'body': 1, 'extra': [2]},   # one outfit set: G1M 3 is a variant of the same pieces (both loaded overlapped)
 'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
 'double_sided': [18, 19],
 'drop': [15, 17],
 'hair': {'texture': 28, 'tint': [0.48, 0.46, 0.41]},   # NT's warm grey (texture 0.36 0.35 0.31; 0.18 came out black, 0.78 white)
 'tex_gain': {4: 1.5},   # the feathers: near black (mean 0.07); NT shows charcoal with blue tips (2.2 came out grey-brown)
 'face': {'texture': 24, 'part': 6, 'keep': [(300, 140, 724, 575)]},   # face paint, eyes, lips: low alpha (skin mask), not scalp
 'lashes': [],
 'lids': {'caps': [14, 16], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
 'tags': {},
 'rebind': {},
 'repose': [{'nt': ['bone_400', 'bone_402', 'bone_404', 'bone_406', 'bone_408', 'bone_410'], 'mid': 'bone_404', 'game': ('l_wing1b', 'l_wing1a')},
            {'nt': ['bone_401', 'bone_403', 'bone_405', 'bone_407', 'bone_409', 'bone_411'], 'mid': 'bone_405', 'game': ('r_wing1b', 'r_wing1a')}],   # NT's wings hang folded: spread like retail's
 # her long side strands (in the hair's one piece). 012 hangs their bones from the chest: from the head to there over half a metre, as its own model
 # does, or they bend at the armpit when she looks aside
 'bone_map': [{'nt': 'bone_420', 'game': 'l_hair', 'front': 0.01, 'span': (1.6, 1.05)}, {'nt': 'bone_421', 'game': 'r_hair', 'front': 0.01, 'span': (1.6, 1.05)}],
 'skirt': [{'parts': [3], 'bones': 'cuffs'}],
 'ride': {2: 3, 12: 3},   # the train's lining and its fur hem with the skirt (a tuft floated off it, the lining came through the red)
 'cape': None,
 'mod': {'folder': 'ultimecia-nt',
         'code': 'eht200',
         'display': 'Ultimecia: Dissidia NT model',
         'models': ['obj/p_eht200_1p.gmo',
                    'obj/p_eht200_1p_a.gmo',
                    'obj/p_eht200_1p_w.gmo',
                    'obj/p_eht200_2p.gmo',
                    'obj/p_eht200_2p_a.gmo',
                    'obj/p_eht200_3p.gmo',
                    'obj/p_eht200_3p_a.gmo']},
 'rig': 'models/p_eht200_1p.gmo',
 'tex': 4096,
 'skin': 'nt',
 'weapons': None}

CAST['fiv100'] = {'name': 'Bartz',
 'package': 'character/p_fiv100_1p1c/p_fiv100_1p1c.gmpk',
 'g1m': {'skeleton': 0, 'body': 1, 'extra': [3]},   # G1M 3: the set with the shoulder armour of the NT reference (G1M 2 has none)
 'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
 'double_sided': [14, 15, 16],
 'drop': [],
 'hair': {'texture': 23, 'tint': [0.25, 0.17, 0.11]},   # brown (0.315 0.217 0.143 came out ash blond)
 'face': {'texture': 19, 'part': 3, 'keep': []},
 'lashes': [],
 'lids': {'caps': [12], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
 'tags': {},
 'rebind': {},
 'cape': {'parts': [9], 'chain': [], 'top': 0.15},
 'swing': [17, 19, 20, 21, 22],
 'summon': {'path': 'item/w_fiv100_14.gmpk', 'script': 1100, 'events': ('30100', '20100'), 'bones': 8, 'hand': 'r_wep', 'light': True},   # the chocobo feather he throws up, and seven more that fly with it; NT has no weapon on him in any scene
 'loose_from': ('wep16', 'wep17'),   # retail's Bartz has a cape only in EX, as weapon parts: NT's found no swing bones and was stiff on his chest
 'mod': {'folder': 'bartz-nt',
         'code': 'fiv100',
         'display': 'Bartz: Dissidia NT model',
         'models': ['obj/p_fiv100_1p.gmo',
                    'obj/p_fiv100_1p_a.gmo',
                    'obj/p_fiv100_1p_w.gmo',
                    'obj/p_fiv100_2p.gmo',
                    'obj/p_fiv100_2p_a.gmo',
                    'obj/p_fiv100_3p.gmo',
                    'obj/p_fiv100_3p_a.gmo']},
 'rig': 'models/p_fiv100_1p.gmo',
 'tex': 4096,
 'skin': 'nt',
 # retail's Bartz fights with his friends' weapons: NT's own of each; wep7 is his Brave Blade. wep18, the stars over his head,
 # stays retail's. wep16 and 17 are his EX cape: NT's body wears one all the time, but not in the 2nd costume (retail's there)
 'weapons': {'one_sheet': True,
             'items': {k: 'item/w_%s.gmpk' % k for k in ('one100_00', 'one100_01', 'two100_02', 'two100_07', 'thr100_00', 'for100_00', 'for101_01', 'sev100_00',
                                                         'nin100_00', 'nin100_01', 'nin100_02', 'eht100_00', 'ten100_00', 'fiv100_00')},
             'keep': {'2p': ('wep16', 'wep17')},
             'slots': [('fit', 'wep0', 'one100_00'), ('fit', 'wep1', 'two100_02'), ('fit', 'wep2', 'thr100_00'), ('fit', 'wep3', 'for100_00'),
                       ('fit', 'wep4', 'sev100_00'), ('fit', 'wep5', 'nin100_00'), ('fit', 'wep6', 'nin100_02'), ('fit', 'wep7', 'fiv100_00', (False, 0)),
                       ('fit', 'wep10', 'one100_01'), ('fit', 'wep11', 'two100_07'), ('fit', 'wep12', 'for101_01', (False, 180)), ('fit', 'wep13', 'eht100_00'),
                       ('fit', 'wep14', 'nin100_01'), ('fit', 'wep15', 'ten100_00'), ('empty', 'wep16'), ('empty', 'wep17')],
             'costumes': {'2p': {'items': {'fiv100_00': 'item/w_fiv100_00_5p1c.gmpk'}}}}}   # the blue Brave Blade

CAST['fiv200'] = {'face_sheet': False,   # helmeted: the 012 rigs have no face sheet (_01a)
 'name': 'Exdeath',
 'skin_gain': 1.0,   # no human skin: his Sss part is the pale armour body, and the gain blew his hands out to white
 'package': 'character/p_fiv200_1p1c/p_fiv200_1p1c.gmpk',
 'g1m': {'skeleton': 0, 'body': 1, 'extra': [2]},   # one outfit set: G1M 3 is a variant of the same pieces (both loaded overlapped)
 'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
 'double_sided': [15],
 'plug': [(101, 2.02), (102, 1.96)],   # shoulder armour and chest: open under the raised arm
 'effects': {'p_fiv200_space': 'rift', 'p_fiv200_flash': 'flash', 'p_fiv200_particles': 'dots', 'p_fiv200_10100particles': 'dots'},   # the void: he takes his sword out of it, and walks into it when he loses
 'effect_pictures': 'rtm/p_fiv200_10100/Event_p_fiv200_10100.gepk',
 'effect_size': {'50000': 1.6},   # all of him goes in
 'scene_events': {1100: (('10100',), ('30100',))},   # the one that goes on with the rift: the sword comes out of it
 'drop': [],
 'hair': {'texture': 12, 'tint': [0.450, 0.413, 0.375]},
 'face': {'texture': None, 'part': None, 'keep': []},
 'lashes': [],
 'lids': {'caps': [], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
 'tags': {13: 'bone_2'},
 'rebind': {},
 'cape': {'parts': [7, 8, 9, 10, 11, 12, 13], 'chain': [], 'top': 0.15},
 'mod': {'folder': 'exdeath-nt',
         'code': 'fiv200',
         'display': 'Exdeath: Dissidia NT model',
         'models': ['obj/p_fiv200_1p.gmo',
                    'obj/p_fiv200_1p_a.gmo',
                    'obj/p_fiv200_1p_w.gmo',
                    'obj/p_fiv200_2p.gmo',
                    'obj/p_fiv200_2p_a.gmo',
                    'obj/p_fiv200_3p.gmo',
                    'obj/p_fiv200_3p_a.gmo']},
 'rig': 'models/p_fiv200_1p.gmo',
 'tex': 4096,
 'skin': 'nt',
 # wep1: the beads and horn on his hip; NT's body wears its own (a small sword stuck out there)
 'weapons': {'items': {'w_fiv200_00': 'item/w_fiv200_00.gmpk'}, 'slots': [('best', 'wep0'), ('empty', 'wep1')]}}

CAST['for100'] = {'name': 'Cecil',
 'package': 'character/p_for100_1p1c/p_for100_1p1c.gmpk',
 'g1m': {'skeleton': 0, 'body': 1, 'extra': [2]},   # one outfit set: G1M 3 is a variant of the same pieces (both loaded overlapped)
 'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
 'double_sided': [17, 18, 19],
 'drop': [2, 201, 205],
 'hair': {'texture': 25, 'tint': [0.660, 0.660, 0.675]},
 'face': {'texture': 21, 'part': 0, 'keep': []},
 'lashes': [],
 'lids': {'caps': [13, 15], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
 'tags': {},
 'rebind': {},
 'cape': {'parts': [12, 21], 'chain': [], 'top': 0.15},
 'mod': {'folder': 'cecil-nt',
         'code': 'for100',
         'display': 'Cecil: Dissidia NT model',
         'models': ['obj/p_for100_1p.gmo',
                    'obj/p_for100_1p_a.gmo',
                    'obj/p_for100_1p_w.gmo',
                    'obj/p_for100_2p.gmo',
                    'obj/p_for100_2p_a.gmo',
                    'obj/p_for100_3p.gmo',
                    'obj/p_for100_3p_a.gmo']},
 'rig': 'models/p_for100_1p.gmo',
 'tex': 4096,
 'skin': 'nt',
 # lance and sword, the Dark Knight's and (form 1) the Paladin's
 'weapons': {'one_sheet': True, 'items': {k: 'item/w_%s.gmpk' % k for k in ('for101_01', 'for101_01_2p1c', 'for100_00', 'for100_00_2p1c')},
             'slots': [('fit', 'wep0', 'for101_01', (False, 180)), ('fit', 'wep1', 'for101_01_2p1c')],
             'forms': {1: [('fit', 'wep0', 'for100_00'), ('fit', 'wep1', 'for100_00_2p1c')]},
             'costumes': {'3p': {'items': {'for101_01': 'item/w_for101_01_3p1c.gmpk', 'for101_01_2p1c': 'item/w_for101_01_4p1c.gmpk',   # grey; the white Paladin's
                                           'for100_00': 'item/w_for100_00_3p1c.gmpk', 'for100_00_2p1c': 'item/w_for100_00_4p1c.gmpk'},
                                 'slots': [('fit', 'wep0', 'for101_01'), ('fit', 'wep1', 'for101_01_2p1c')],
                                 'forms': {1: [('fit', 'wep0', 'for100_00', (False, 0)), ('fit', 'wep1', 'for100_00_2p1c')]}}}}}   # end for end by shape alone

CAST['for110'] = {'name': 'Kain',
 'package': 'character/p_for110_1p1c/p_for110_1p1c.gmpk',
 'g1m': {'skeleton': 0, 'body': 1, 'extra': [2]},   # (G1M 3: a second armour variant over the same body),
 'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25],
          # the spear hand closed round the shaft in the idle, the guard and the EX grips (user, 23 Dec: open, then through it)
          'wrap': {'LeftHand': {'axis': ((0.6785, 1.1556, -0.06), (-0.0078, 0.0077, 1)), 'radius': 0.016, 'firm': False, 'motions': {'_000A': 3, '_020A': 1, '_620A': 1}}}},
 'double_sided': [4, 5],
 'drop': [],
 'hair': {'texture': None, 'tint': [1, 1, 1]},   # texture 4 is the helmet, gold trim and hair in one: a tint recoloured the armour,
 'face': {'texture': 18, 'part': 1, 'keep': []},
 'lashes': [],
 'lids': {'caps': [], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
 'tags': {},
 'rebind': {},
 'cape': {'parts': [102, 202], 'chain': [], 'top': 0.15},
 'mod': {'folder': 'kain-nt',
         'code': 'for110',
         'display': 'Kain: Dissidia NT model',
         'models': ['obj/p_for110_1p.gmo',
                    'obj/p_for110_1p_a.gmo',
                    'obj/p_for110_1p_w.gmo',
                    'obj/p_for110_2p.gmo',
                    'obj/p_for110_2p_a.gmo',
                    'obj/p_for110_3p.gmo',
                    'obj/p_for110_3p_a.gmo']},
 'rig': 'models/p_for110_1p.gmo',
 'tex': 4096,
 'skin': 'nt',
 # its way round given: the barbed point down in his idle (both ends are blades: the shape fit had it upside down, 0.085 to 0.095)
 'weapons': {'items': {'w_for110_00': 'item/w_for110_00.gmpk'}, 'slots': [('fit', 'wep0', 'w_for110_00', (False, 0))],
             # retail's other spears: the forked one, the traveller's; both have the double-pointed one in EX Mode
             'costumes': {c: {'one_sheet': True, 'items': {'w_for110_00': 'item/w_for110_00_%s.gmpk' % v, 'ex': 'item/w_for110_00_3p1c.gmpk'},
                              'slots': [('fit', 'wep0', 'w_for110_00', way)], 'forms': {1: [('fit', 'wep0', 'ex')]}}
                          for c, v, way in (('2p', '2p1c', (True, 0)), ('3p', '4p1c', None))}}}

GOLBEZ_CAPE = {'bones': [['b_mant3c', 'b_mant3b', 'b_mant3a'], ['l_mant2c', 'l_mant2b', 'l_mant2a'], ['l_mant1c', 'l_mant1b', 'l_mant1a']],
               'neck': ((0.18, 0.32), (1.75, 2.0)), 'y': (2.1, 1.6)}   # round his shoulders to the front, as 012's (user, 18 Dec)
def _shadow_dragon(item, *cape):
    """EX Mode: NT's Shadow Dragon wound round him as 012's is: its head on his left shoulder, over his back, across the chest and
    round the waist, his gold lines purple. Its front legs (part 0) are left out: they came through the cape"""
    return {'coil': {'item': item, 'drop': (0,), 'scale': 0.75, 'skip': cape, 'wide': 62,
                     'on': ('Hips', 'Spine', 'Spine1', 'LeftShoulder', 'RightShoulder'),
                     'path': [(52, 266, 40, 0, 1, .1), (50, 265, 10, 0, 1, 0), (48, 259, -18, 0, 1, -.5), (36, 236, -36, 0, .5, -1),
                              (205, 180, -.2), (190, -90, .9), (180, -30, 1.0), (172, 30, 1.0), (165, 90, .9), (158, 180, 0),
                              (152, -90, .9), (146, -20, 1.0), (138, 50, 1.0), (130, 100, 1.0)]},
            'hue': ((12, 60), 268, None)}


CAST['for200'] = {'wrap': [{'part': 3, **GOLBEZ_CAPE}],
 'face_sheet': False,   # helmeted: the 012 rigs have no face sheet (_01a)
 'bone_map': [{'nt': 'bone_300', 'game': 'l_shoulder', 'fade': 0}, {'nt': 'bone_301', 'game': 'r_shoulder', 'fade': 0}],   # the
     # cape's front wrap (NT's upper-arm twist bones) with the pads: on the upper arms it went with them and the cape behind
     # did not, a stretched sheet between (user, 18 Dec)
 'pin': {107: {'l_shoulder': 1.0}, 108: {'l_shoulder': 1.0},   # the pads rigid, as Jecht's pauldron (user: part way with the
         109: {'r_shoulder': 1.0}, 110: {'r_shoulder': 1.0}},     # arms they stretched)
 'ex': {1: _shadow_dragon('item/w_for200_00.gmpk', 3)},
 'camera_stays': {1200: (54, 88, 30, 54)},   # NT's camera then follows his dragon, which isn't in 012's victory
 'name': 'Golbez',
 'package': 'character/p_for200_1p1c/p_for200_1p1c.gmpk',
 'g1m': {'skeleton': 0, 'body': 1, 'extra': [2]},   # one outfit set: G1M 3 is a variant of the same pieces (both loaded overlapped)
 'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
 'double_sided': [],
 'drop': [0, 1, 202],
 'hair': {'texture': None, 'tint': [0.300, 0.285, 0.270]},
 'face': {'texture': 8, 'part': 106, 'keep': []},
 'lashes': [],
 'lids': {'caps': [], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
 'tags': {},
 'rebind': {},
 'cape': {'parts': [3], 'chain': [], 'top': 0.15},
 'mod': {'folder': 'golbez-nt',
         'code': 'for200',
         'display': 'Golbez: Dissidia NT model',
         'models': ['obj/p_for200_1p.gmo',
                    'obj/p_for200_1p_a.gmo',
                    'obj/p_for200_1p_w.gmo',
                    'obj/p_for200_2p.gmo',
                    'obj/p_for200_2p_a.gmo',
                    'obj/p_for200_3p.gmo',
                    'obj/p_for200_3p_a.gmo']},
 'rig': 'models/p_for200_1p.gmo',
 'tex': 4096,
 'skin': 'nt',
 'weapons': None}

def _tail(*parts):   # Zidane's tail, along 012's (each outfit numbers its parts anew)
    return [{'part': list(parts), 'chain': ['tail3', 'tail2', 'tail1'], 'turn': False, 'host': 'hip', 'top': 0.1, 'soft': 0.16}]


CAST['nin100'] = {'name': 'Zidane',
 'package': 'character/p_nin100_1p1c/p_nin100_1p1c.gmpk',
 'g1m': {'skeleton': 0, 'body': 1, 'extra': [2]},   # one outfit set: G1M 3 is a variant of the same pieces (both loaded overlapped)
 'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
 'double_sided': [43, 44, 45, 46, 48, 50, 51],
 'drop': [32, 47, 49, 200, 205],
 'hair': {'texture': 26, 'tint': [0.660, 0.540, 0.300]},
 'face': {'texture': 22, 'part': 29, 'keep': []},
 'lashes': [],
 'lids': {'caps': [41], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
 'tags': {},
 'rebind': {},
 'hang': _tail(6, 40),
 'scene_braid': 'b_hair',
 'scene_strand': (('tail3', 'tail2', 'tail1'), 'bone_400'),   # in NT's scenes along NT's own 13 bones, from this one
 'pin': {51: {'b_hair': 1.0},   # the hair tail (cloth bones the fit put on the right hand)
         104: {'belt': 1.0}, 105: {'belt': 1.0}},   # the sheath in one piece: its tip had stayed on the hip, bent off
 'cape': None,
 'mod': {'folder': 'zidane-nt',
         'code': 'nin100',
         'display': 'Zidane: Dissidia NT model',
         'models': ['obj/p_nin100_1p.gmo',
                    'obj/p_nin100_1p_a.gmo',
                    'obj/p_nin100_1p_w.gmo',
                    'obj/p_nin100_2p.gmo',
                    'obj/p_nin100_2p_a.gmo',
                    'obj/p_nin100_3p.gmo',
                    'obj/p_nin100_3p_a.gmo']},
 'rig': 'models/p_nin100_1p.gmo',
 'tex': 4096,
 'skin': 'nt',
 'weapons': {'items': {'w_nin100_00': 'item/w_nin100_00.gmpk',
                       'w_nin100_01': 'item/w_nin100_01.gmpk',
                       'w_nin100_02': 'item/w_nin100_02.gmpk'},
             'slots': [('best', 'wep0'), ('best', 'wep1'), ('best', 'wep2')]}}

CAST['nin200'] = {'name': 'Kuja',
 'package': 'character/p_nin200_1p1c/p_nin200_1p1c.gmpk',
 'g1m': {'skeleton': 0, 'body': 1, 'extra': [2, 3]},
 'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
 'double_sided': [21, 22, 23, 24],
 'drop': [13, 18, 20, 104],
 'hair': {'texture': 29, 'tint': [0.645, 0.630, 0.660]},
 'face': {'texture': 20, 'part': 11, 'keep': []},
 'lashes': [],
 'lids': {'caps': [17, 19], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
 'tags': {14: 'bone_2', 15: 'bone_2', 16: 'bone_2'},
 'rebind': {},
 'cape': {'parts': [14, 15, 16], 'chain': [], 'top': 0.15},
 'mod': {'folder': 'kuja-nt',
         'code': 'nin200',
         'display': 'Kuja: Dissidia NT model',
         'models': ['obj/p_nin200_1p.gmo',
                    'obj/p_nin200_1p_a.gmo',
                    'obj/p_nin200_1p_w.gmo',
                    'obj/p_nin200_2p.gmo',
                    'obj/p_nin200_2p_a.gmo',
                    'obj/p_nin200_3p.gmo',
                    'obj/p_nin200_3p_a.gmo']},
 'rig': 'models/p_nin200_1p.gmo',
 'tex': 4096,
 'skin': 'nt',
 'weapons': {'items': {'w_nin200_00': 'item/w_nin200_00.gmpk'},
             'paint': {'w_nin200_00': ('effect/e_nin200.gepk', 101)},
             'slots': [('best', 'wep0'), ('best', 'wep1'), ('best', 'wep2'), ('best', 'wep3'), ('best', 'wep4')]}}

CAST['one100'] = {'name': 'Warrior of Light',
 'package': 'character/p_one100_1p1c/p_one100_1p1c.gmpk',
 'g1m': {'skeleton': 0, 'body': 1, 'extra': [2]},   # (G1M 3: the other armour set; both together z-fought gold/blue)
 'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
 'double_sided': [7, 8, 9, 11],
 'drop': [3, 10, 214, 216, 217],
 'tex_gain': {24: 2.8},   # the undersuit: near black (mean 14/255) that NT's sheen shows charcoal; 012 drew it flat black
 'hair': {'texture': 44, 'tint': [0.39, 0.39, 0.42]},   # NT's silver (texture grey 0.33; 0.615 came out white)
 'face': {'texture': 40, 'part': 1, 'keep': []},
 'lashes': [],
 'lids': {'caps': [12, 14], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
 'tags': {},
 'rebind': {},
 'cape': {'parts': [4, 5, 6], 'chain': [], 'top': 0.15},
 'mod': {'folder': 'warrior-of-light-nt',
         'code': 'one100',
         'display': 'Warrior of Light: Dissidia NT model',
         'models': ['obj/p_one100_1p.gmo',
                    'obj/p_one100_1p_a.gmo',
                    'obj/p_one100_1p_w.gmo',
                    'obj/p_one100_2p.gmo',
                    'obj/p_one100_2p_a.gmo',
                    'obj/p_one100_3p.gmo',
                    'obj/p_one100_3p_a.gmo']},
 'rig': 'models/p_one100_1p.gmo',
 'tex': 4096,
 'skin': 'nt',
 'weapons': {'items': {'w_one100_00': 'item/w_one100_00.gmpk',
                       'w_one100_01': 'item/w_one100_01.gmpk',
                       'w_one100_02': 'item/w_one100_02.gmpk', 'red': 'item/w_one100_01_5p1c.gmpk'},
             'one_sheet': True,
             'slots': [('fit', 'wep0', 'w_one100_00'), ('fit', 'wep1', 'w_one100_01')],
             'forms': {1: [('fit', 'wep0', 'w_one100_00'), ('fit', 'wep1', 'red')]},      # retail's shield is red there, and in the 2nd costume
             'costumes': {'2p': {'slots': [('fit', 'wep0', 'w_one100_00'), ('fit', 'wep1', 'red')]}, '3p': {'forms': {}}}}}

CAST['one200'] = {'hand_reach': 1.0,   # his claws close round the shaft further from the palm
 'face_sheet': False,   # helmeted: the 012 rigs have no face sheet (_01a)
 'retail_skin': [(4, 1.75, 1.95)],   # the cape's collar: it went up with his raised arm and bared the hollow chest under it
 'name': 'Garland',
 'package': 'character/p_one200_1p1c/p_one200_1p1c.gmpk',
 'g1m': {'skeleton': 0, 'body': 1, 'extra': [2]},   # G1M 3 is a second full armour set (helmet, torso, hips, arms): both mixed
 'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
 'double_sided': [],
 'drop': [],
 'hair': {'texture': None, 'tint': [0.600, 0.585, 0.555]},
 'face': {'texture': 12, 'part': 109, 'keep': []},   # the helmet (G1M 2)
 'lashes': [],
 'lids': {'caps': [], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
 'tags': {},
 'rebind': {},
 'cape': {'parts': [4], 'chain': [], 'top': 0.15},
 'mod': {'folder': 'garland-nt',
         'code': 'one200',
         'display': 'Garland: Dissidia NT model',
         'models': ['obj/p_one200_1p.gmo',
                    'obj/p_one200_1p_a.gmo',
                    'obj/p_one200_1p_w.gmo',
                    'obj/p_one200_2p.gmo',
                    'obj/p_one200_2p_a.gmo',
                    'obj/p_one200_3p.gmo',
                    'obj/p_one200_3p_a.gmo']},
 'rig': 'models/p_one200_1p.gmo',
 'tex': 4096,
 'skin': 'nt',
 'metal': 0.8,   # NT's silver albedo is its metal: dark gunmetal in NT, pale silver flat (user, 17 Dec)
 # the sword whole, by its grip: blade on r_wep, shaft and plume on chn6, its shaft again as the chain's rods
 # wep4 (the blade at the chain's end, on chn5) lies against it as retail's does
 'weapons': {'one_sheet': True,
             'items': {'w_one200_00': 'item/w_one200_00.gmpk',
                       'w_one200_01': 'item/w_one200_01.gmpk',
                       'w_one200_02': 'item/w_one200_02.gmpk'},
             'slots': [('hold', 'wep5', 'w_one200_00', 'r_wep', 'wep0'),
                       ('rod', 'wep1', 'wep0'), ('rod', 'wep2', 'wep0'), ('rod', 'wep3', 'wep0'),
                       ('like', 'wep4', 'wep5'),
                       ('hold', 'wep6', 'w_one200_01', 'r_wep', False),   # the sword split in two: without the piece in wep7
                       ('hold', 'wep7', 'w_one200_02', 'l_wep', None)],
             'costumes': {c: {'items': {'w_one200_0%d' % n: 'item/w_one200_0%d_%s.gmpk' % (n, v) for n in range(3)}}
                          for c, v in (('2p', 'ex3p1c'), ('3p', '2p1c'))}}}                 # the plain grey one; the black one with the fire in it

CAST['sev200'] = {'name': 'Sephiroth',
 'hang': [{'part': 35, 'bone': 'r_chain1', 'top': 0.1},   # the beads on his wrist: half on the arm they stood out stiff behind it
          {'part': 36, 'bone': 'r_chain2', 'top': 0.15, 'turn': False}],   # and the long string at his belt
 'pin': {37: {'hip': 1.0}, 38: {'hip': 1.0}},   # the two short strings: with the belt (half on the coat's flap they swung off it)
 'package': 'character/p_sev200_1p1c/p_sev200_1p1c.gmpk',
 'g1m': {'skeleton': 0, 'body': 1, 'extra': [2]},   # one outfit set: G1M 3 is a variant of the same pieces (both loaded overlapped)
 'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
 'double_sided': [44, 45, 46, 47, 48, 49, 50],
 'drop': [34, 41, 43],
 'hair': {'texture': 29, 'tint': [0.34, 0.36, 0.38]},   # NT's grey-lavender silver (texture mean 0.25, 0.27, 0.28; 0.615 came out near white),
 'face': {'texture': 25, 'part': 32, 'keep': []},
 'lashes': [],
 'lids': {'caps': [40, 42], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
 'tags': {},
 'rebind': {},
 'cape': None,
 'mod': {'folder': 'sephiroth-nt',
         'code': 'sev200',
         'display': 'Sephiroth: Dissidia NT model',
         'models': ['obj/p_sev200_1p.gmo',
                    'obj/p_sev200_1p_a.gmo',
                    'obj/p_sev200_1p_w.gmo',
                    'obj/p_sev200_2p.gmo',
                    'obj/p_sev200_2p_a.gmo',
                    'obj/p_sev200_3p.gmo',
                    'obj/p_sev200_3p_a.gmo']},
 'rig': 'models/p_sev200_1p.gmo',
 'tex': 4096,
 'skin': 'nt',
 'weapons': {'items': {'w_sev200_00': 'item/w_sev200_00.gmpk'}, 'slots': [('best', 'wep0')]}}

CAST['six100'] = {'name': 'Terra',
 'attach': [13],   # the cape: its top joined to the shoulders it hangs from (a gap there, user 18 Dec)
 'package': 'character/p_six100_1p1c/p_six100_1p1c.gmpk',
 'g1m': {'skeleton': 0, 'body': 1, 'extra': [2]},
 'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
 # (3, 18: the hair bow and ornament; 14-16, 32-36: the waist sashes and ribbons; one-sided they were gone from one side)
 'double_sided': [3, 14, 15, 16, 18, 19, 20, 21, 22, 23, 27, 32, 33, 34, 35, 36, 41, 42, 43, 44, 45, 46, 47],
 'drop': [12, 24, 25, 26, 28, 29, 30, 31, 37, 38, 39, 40, 200],
 'hair': {'texture': 24, 'tint': [0.540, 0.585, 0.375]},
 'face': {'texture': 20, 'part': 9, 'keep': []},
 'lashes': [],
 'lids': {'caps': [17], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
 'tags': {32: 'bone_10', 33: 'bone_4', 35: 'bone_4'},
 'rebind': {},
 'cape': {'parts': [13, 32, 33, 34, 35, 36, 41, 42, 43, 44, 45, 46, 47], 'chain': [], 'top': 0.15},
 'mod': {'folder': 'terra-nt',
         'code': 'six100',
         'display': 'Terra: Dissidia NT model',
         'models': ['obj/p_six100_1p.gmo',
                    'obj/p_six100_1p_a.gmo',
                    'obj/p_six100_1p_w.gmo',
                    'obj/p_six100_2p.gmo',
                    'obj/p_six100_2p_a.gmo',
                    'obj/p_six100_3p.gmo',
                    'obj/p_six100_3p_a.gmo']},
 'rig': 'models/p_six100_1p.gmo',
 'tex': 4096,
 'skin': 'nt',
 'weapons': {'items': {'w_six100_00': 'item/w_six100_00.gmpk'}, 'slots': [('best', 'wep0')],
             'costumes': {'3p': {'one_sheet': True, 'items': {'ice': 'item/w_six100_00_3p1c.gmpk'}, 'slots': [('fit', 'wep0', 'w_six100_00')],
                                 'forms': {1: [('fit', 'wep0', 'ice')]}}}}}     # the teal Trance's

def _plume(r, item, parts, cards=False):   # Kefka's plume: an NT item on his head (012 has it on the body, and his EX wings in the weapon slots)
    ids = [1000 + k for k in range(parts)]
    r.update(wear=[(item, 'bone_12')], double_sided=list(r.get('double_sided') or ()) + ids,
             hang=[{'part': ids, 'chain': ['b_hair1'], 'top': 0.3}])
    if cards:
        r['cards'] = {1000: None}                            # (its own colours)


CAST['six200'] = {'name': 'Kefka',
 'pin': {26: {'l_cloth1a': 1.0},   # the fan's dark ribbons with the rest of the fan (one stood off on the clavicle)
         28: {'r_cloth3a': 1.0}},  # the sash's fringe with the sash (part 17; it stayed at his hip and floated by his foot)
 'package': 'character/p_six200_1p1c/p_six200_1p1c.gmpk',
 'g1m': {'skeleton': 0, 'body': 1, 'extra': [2]},
 'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
 'double_sided': [22],
 'drop': [3, 200],
 'hair': {'texture': 21, 'tint': [0.660, 0.570, 0.345]},
 'face': {'texture': 17, 'part': 0, 'keep': []},
 'lashes': [],
 'lids': {'caps': [18, 20], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
 'tags': {27: 'bone_10', 28: 'bone_2'},
 'rebind': {},
 'cape': {'parts': [16, 17, 27, 28], 'chain': [], 'top': 0.15},
 'mod': {'folder': 'kefka-nt',
         'code': 'six200',
         'display': 'Kefka: Dissidia NT model',
         'models': ['obj/p_six200_1p.gmo',
                    'obj/p_six200_1p_a.gmo',
                    'obj/p_six200_1p_w.gmo',
                    'obj/p_six200_2p.gmo',
                    'obj/p_six200_2p_a.gmo',
                    'obj/p_six200_3p.gmo',
                    'obj/p_six200_3p_a.gmo']},
 'rig': 'models/p_six200_1p.gmo',
 'tex': 4096,
 'skin': 'nt'}   # no 'weapons': wep0 and wep1 are his wings in the moves of his normal form (his EX body has NT's)
_plume(CAST['six200'], 'item/w_six200_00.gmpk', 3, cards=True)

CAST['ten100'] = {'name': 'Tidus',
 'item': {'path': 'item/w_ten100_01.gmpk', 'script': 1200},   # his blitzball: he throws it up, the camera follows it
 'rigid': [37],   # (and stiff: between hip and thigh it stretched when he ran)
 'retail_skin': [37],   # the right-thigh flap (NT cloth on his hips): on the thigh as retail's, not on the chain hanging off it
 'package': 'character/p_ten100_1p1c/p_ten100_1p1c.gmpk',
 'g1m': {'skeleton': 0, 'body': 1, 'extra': [2]},   # one outfit set: G1M 3 is a variant of the same pieces (both loaded overlapped)
 'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
 'double_sided': [32, 33, 34, 35, 36],
 'covered': {19: ('r_femur', 0.62)},   # the thigh in the long trouser leg
 'drop': [31, 210, 216],
 'hair': {'texture': 24, 'tint': [0.44, 0.32, 0.16]},   # honey (0.63 0.51 0.27 and 0.52 0.40 0.20 came out bright yellow),
 'face': {'texture': 20, 'part': 21, 'keep': []},
 'lashes': [],
 'lids': {'caps': [30], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
 'tags': {26: 'bone_2', 27: 'bone_2'},
 'rebind': {},
 'cape': {'parts': [26, 27, 28, 37], 'chain': [], 'top': 0.15},
 'mod': {'folder': 'tidus-nt',
         'code': 'ten100',
         'display': 'Tidus: Dissidia NT model',
         'models': ['obj/p_ten100_1p.gmo',
                    'obj/p_ten100_1p_a.gmo',
                    'obj/p_ten100_1p_w.gmo',
                    'obj/p_ten100_2p.gmo',
                    'obj/p_ten100_2p_a.gmo',
                    'obj/p_ten100_3p.gmo',
                    'obj/p_ten100_3p_a.gmo']},
 'rig': 'models/p_ten100_1p.gmo',
 'tex': 4096,
 'skin': 'nt',
 # wep1 is his EX sword (Caladbolg): NT has none, retail's stays
 'weapons': {'items': {'w_ten100_00': 'item/w_ten100_00.gmpk'}, 'slots': [('best', 'wep0')]}}

CAST['ten110'] = {'name': 'Yuna',
 # the wedding dress: its train, and the panels at its sides with what 012 has on the shins
 'scene_dress': {'b_cloth': (1, 0.32, 0.16), 'lb_cloth1': (2, 0.13, 0.03), 'rb_cloth1': (-2, 0.13, 0.03), 'l_tibia_00': (2, 0.13, 0.03), 'r_tibia_00': (-2, 0.13, 0.03)},
 'scene_hems': ('ten110_3p',),
 'summon': {'path': 'item/w_ten110_02.gmpk', 'script': 1100, 'events': ('10100', '30100'), 'bones': 36},   # Valefor, whose head she strokes
 'package': 'character/p_ten110_1p1c/p_ten110_1p1c.gmpk',
 'cloth_smooth': 24,   # cloth weight passes: at 4 the sleeve's lining came through its outside at the bent elbow
 'g1m': {'skeleton': 0, 'body': 1, 'extra': [2]},   # one outfit set: G1M 3 is a variant of the same pieces (both loaded overlapped)
 'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
 'double_sided': [32, 33, 34, 35],
 'drop': [29, 31],
 'hair': {'texture': 35, 'tint': [0.255, 0.180, 0.128]},
 'face': {'texture': 31, 'part': 14, 'keep': []},
 'lashes': [],
 'lids': {'caps': [28, 30], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
 'tags': {19: 'bone_10', 20: 'bone_10', 21: 'bone_10', 22: 'bone_10'},
 'rebind': {},
 'cape': {'parts': [19, 20, 21, 22, 36, 37], 'chain': [], 'top': 0.15},
 'mod': {'folder': 'yuna-nt',
         'code': 'ten110',
         'display': 'Yuna: Dissidia NT model',
         'models': ['obj/p_ten110_1p.gmo',
                    'obj/p_ten110_1p_a.gmo',
                    'obj/p_ten110_1p_w.gmo',
                    'obj/p_ten110_2p.gmo',
                    'obj/p_ten110_2p_a.gmo',
                    'obj/p_ten110_3p.gmo',
                    'obj/p_ten110_3p_a.gmo']},
 'rig': 'models/p_ten110_1p.gmo',
 'tex': 4096,
 'skin': 'nt',
 'weapons': {'items': {'w_ten110_00': 'item/w_ten110_00.gmpk', 'w_ten110_02': 'item/w_ten110_02.gmpk'}, 'slots': [('best', 'wep0')]}}

CAST['ten200'] = {'name': 'Jecht',
 'item': {'path': 'item/w_ten200_01.gmpk', 'script': 1200, 'until': 108},   # the ball he kicks away (it then stays in the air where it burst)
 'rigid': [{'part': 100, 'bone': 'shoulder'}],   # the pauldron: metal, it bent with his arm in his idle
 'package': 'character/p_ten200_1p1c/p_ten200_1p1c.gmpk',
 'g1m': {'skeleton': 0, 'body': 1, 'extra': [3]},   # G1M 3: the set with the shoulder armour of the NT reference (G1M 2 has none)
 'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
 'double_sided': [16, 17, 18],
 'drop': [8, 13, 15, 19, 20],
 'hair': {'texture': 29, 'tint': [0.150, 0.112, 0.090]},
 'cards': {0: [0.170, 0.125, 0.095]},   # the beard: fine strands (alpha), drawn opaque it was a black block
 'pin': {9: {'hip': 1.0}},   # the right slung belt: retail has only the left one's bone (l_belt); on the right loincloth flap it swung with the leg
 'face': {'texture': 25, 'part': 6, 'keep': []},
 'lashes': [],
 'lids': {'caps': [12, 14], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
 'tags': {},
 'rebind': {},
 'cape': {'parts': [9, 10, 11], 'chain': [], 'top': 0.15},
 'mod': {'folder': 'jecht-nt',
         'code': 'ten200',
         'display': 'Jecht: Dissidia NT model',
         'models': ['obj/p_ten200_1p.gmo',
                    'obj/p_ten200_1p_a.gmo',
                    'obj/p_ten200_1p_w.gmo',
                    'obj/p_ten200_2p.gmo',
                    'obj/p_ten200_2p_a.gmo',
                    'obj/p_ten200_3p.gmo',
                    'obj/p_ten200_3p_a.gmo']},
 'rig': 'models/p_ten200_1p.gmo',
 'tex': 4096,
 'skin': 'nt',
 'weapons': {'items': {'w_ten200_00': 'item/w_ten200_00.gmpk', 'w_ten200_01': 'item/w_ten200_01.gmpk'}, 'slots': [('best', 'wep0')]}}

CAST['thr100'] = {'name': 'Onion Knight',
 'package': 'character/p_thr100_1p1c/p_thr100_1p1c.gmpk',
 'g1m': {'skeleton': 0, 'body': 1, 'extra': [2]},   # one outfit set: G1M 3 is a variant of the same pieces (both loaded overlapped)
 'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
 'double_sided': [27, 28, 29, 31, 32, 33, 34, 35, 37, 40, 41],
 'drop': [11, 30],
 'hair': {'texture': 25, 'tint': [0.465, 0.360, 0.240]},   # 25 = his hair; 0 is the helmet plume / fur (white, as in NT and 012)
 'face': {'texture': 21, 'part': 9, 'keep': []},
 'lashes': [28, 29, 34, 35],
 'lids': {'caps': [23, 25], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
 'tags': {20: 'bone_1'},
 'rebind': {},
 'cape': {'parts': [17, 18, 19, 40, 41, 42], 'chain': [], 'top': 0.15},
 'ride': {36: 12, 16: 12, 39: 12},   # the skirt's hem, tassels and their beads with the skirt (they lay on the thighs and hung clear of it in a run)
 'mod': {'folder': 'onion-knight-nt',
         'code': 'thr100',
         'display': 'Onion Knight: Dissidia NT model',
         'models': ['obj/p_thr100_1p.gmo',
                    'obj/p_thr100_1p_a.gmo',
                    'obj/p_thr100_1p_w.gmo',
                    'obj/p_thr100_2p.gmo',
                    'obj/p_thr100_2p_a.gmo',
                    'obj/p_thr100_3p.gmo',
                    'obj/p_thr100_3p_a.gmo']},
 'rig': 'models/p_thr100_1p.gmo',
 'tex': 4096,
 'skin': 'nt',
 # the Knight's sword (his wep1: a speck on the belt), form 1 the Ninja's two, form 2 the Sage's staff
 'weapons': {'one_sheet': True, 'items': {k: 'item/w_%s.gmpk' % k for k in ('thr100_00', 'thr101_01', 'thr101_02', 'thr102_04')},
             'slots': [('fit', 'wep0', 'thr100_00'), ('fit', 'wep1', 'thr100_00')],
             'forms': {1: [('fit', 'wep0', 'thr101_01'), ('fit', 'wep1', 'thr101_02')], 2: [('fit', 'wep0', 'thr102_04')]}}}

CAST['thr200'] = {'name': 'Cloud of Darkness',
 'cloth': [1, 2], 'loose_from': ['wep2'],   # the cape (NT swings it on its own bones, unflagged) onto retail's cape: her wep2
 'cutout': [4],   # the body markings: their alpha is their shape (drawn opaque, grey blocks lay over her skin)
 'effects': {'p_thr200_50000_smoke': 'smoke', 'p_thr200_50000_flash': 'flash'},   # what hides her going away in the defeat
 'effect_pictures': 'rtm/p_thr200_10000/Event_p_thr200_10000.gepk',
 'package': 'character/p_thr200_1p1c/p_thr200_1p1c.gmpk',
 'g1m': {'skeleton': 0, 'body': 1, 'extra': [2]},   # one outfit set: G1M 3 is a variant of the same pieces (both loaded overlapped)
 'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
 'double_sided': [13],
 'drop': [7, 10, 12, 201],
 'hair': {'texture': 24, 'tint': [0.555, 0.555, 0.585]},
 'face': {'texture': 20, 'part': 4, 'keep': []},
 'lashes': [],
 'lids': {'caps': [9, 11], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
 'tags': {},
 'rebind': {},
 'cape': None,
 'mod': {'folder': 'cloud-of-darkness-nt',
         'code': 'thr200',
         'display': 'Cloud of Darkness: Dissidia NT model',
         'models': ['obj/p_thr200_1p.gmo',
                    'obj/p_thr200_1p_a.gmo',
                    'obj/p_thr200_1p_w.gmo',
                    'obj/p_thr200_2p.gmo',
                    'obj/p_thr200_2p_a.gmo',
                    'obj/p_thr200_3p.gmo',
                    'obj/p_thr200_3p_a.gmo']},
 'rig': 'models/p_thr200_1p.gmo',
 'tex': 4096,
 'skin': 'nt',
 'weapons': None}   # NT's tentacle items do not fit the 012 tentacle parts (thin floating sticks): the retail ones stay

CAST['two100'] = {'name': 'Firion',
 'package': 'character/p_two100_1p1c/p_two100_1p1c.gmpk',
 'g1m': {'skeleton': 0, 'body': 1, 'extra': [2]},   # one outfit set: G1M 3 is a variant of the same pieces (both loaded overlapped)
 'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
 'double_sided': [55, 56, 57, 58, 60],
 'hang': [{'part': 60, 'chain': ['hair2', 'hair1']}],   # the ponytail
 'drop': [26, 59, 204],
 'hair': {'texture': 24, 'tint': [0.630, 0.630, 0.645]},
 'face': {'texture': 20, 'part': 24, 'keep': []},
 'lashes': [],
 'lids': {'caps': [51, 53], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
 'tags': {48: 'bone_20'},
 'rebind': {},
 'cape': {'parts': [45, 46, 47, 48, 49], 'chain': [], 'top': 0.15},
 'mod': {'folder': 'firion-nt',
         'code': 'two100',
         'display': 'Firion: Dissidia NT model',
         'models': ['obj/p_two100_1p.gmo',
                    'obj/p_two100_1p_a.gmo',
                    'obj/p_two100_1p_w.gmo',
                    'obj/p_two100_2p.gmo',
                    'obj/p_two100_2p_a.gmo',
                    'obj/p_two100_3p.gmo',
                    'obj/p_two100_3p_a.gmo']},
 'rig': 'models/p_two100_1p.gmo',
 'tex': 4096,
 'skin': 'nt',
 'weapons': {'one_sheet': True, 'items': {'w_two100_0%d' % n: 'item/w_two100_0%d.gmpk' % n for n in (1, 2, 3, 5, 6, 7, 8)},
             'scene_as': {'w_two100_00': 'w_two100_01'},    # the sword in its scabbard: NT has only its hilt there
             'slots': [('fit', 'wep0', 'w_two100_01'), ('fit', 'wep1', 'w_two100_02'), ('fit', 'wep2', 'w_two100_08'),
                       ('fit', 'wep3', 'w_two100_05'), ('fit', 'wep4', 'w_two100_07'), ('fit', 'wep5', 'w_two100_03'),
                       ('fit', 'wep6', 'w_two100_06'),
                       # worn: the sword on his hip (retail: its hilt in the scabbard, NT has none), spear and bow on the back, staff, axe, knives on the shins
                       ('same', 'wep10', 'wep0'), ('same', 'wep11', 'wep1'), ('same', 'wep12', 'wep2'),
                       ('same', 'wep13', 'wep3'), ('same', 'wep14', 'wep4'), ('same', 'wep15', 'wep5'),
                       ('same', 'wep16', 'wep6')]}}

CAST['two200'] = {'name': 'The Emperor',
 'skirt': [{'parts': [14], 'bones': 'cloth', 'y': (1.2, 1.08), 'out': 0.02, 'tuck': ([0], 0.02), 'dye': 0.05}],   # the pink hip cloth (part way with his legs, a thigh stood out of it even at rest)
 'attach': [11],   # the cape: joined to the shoulder mantle it hangs from
 'package': 'character/p_two200_1p1c/p_two200_1p1c.gmpk',
 'g1m': {'skeleton': 0, 'body': 1, 'extra': [2, 3]},
 'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
 'double_sided': [19, 20, 21, 22, 23, 24],
 'drop': [10, 16, 18],
 'hair': {'texture': 24, 'tint': [0.62, 0.53, 0.41]},   # sandy, violet tips (NT shot; 0.62 0.62 0.66 came out white and lilac)
 'face': {'texture': 20, 'part': 8, 'keep': []},
 'lashes': [],
 'lids': {'caps': [15, 17], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
 'tags': {},
 'rebind': {},
 # the front locks on retail's (f_hair, where NT's lie); the long back hair on b_hair2 as it lies (on b_hair1, which
 # swings retail's hair sticking out behind, it flew up)
 'hang': [{'part': [23, 12], 'bone': 'f_hair', 'top': 0.65},   # (each lock with its beads, 12 and 13; whole on the bone only
          {'part': [24, 13], 'bone': 'f_hair', 'top': 0.65},   # where retail's are, below his chin: higher up they swung across his nose)
          {'part': 22, 'bone': 'b_hair2', 'turn': False}],
 'cape': {'parts': [11, 22], 'chain': [], 'top': 0.15},
 'mod': {'folder': 'emperor-nt',
         'code': 'two200',
         'display': 'The Emperor: Dissidia NT model',
         'models': ['obj/p_two200_1p.gmo',
                    'obj/p_two200_1p_a.gmo',
                    'obj/p_two200_1p_w.gmo',
                    'obj/p_two200_2p.gmo',
                    'obj/p_two200_2p_a.gmo',
                    'obj/p_two200_3p.gmo',
                    'obj/p_two200_3p_a.gmo']},
 'rig': 'models/p_two200_1p.gmo',
 'tex': 4096,
 'skin': 'nt',
 'weapons': {'items': {'w_two200_00': 'item/w_two200_00.gmpk',
                       'w_two200_01_3p2c': 'item/w_two200_01_3p2c.gmpk',
                       'w_two200_01_3p3c': 'item/w_two200_01_3p3c.gmpk'},
             'slots': [('best', 'wep0')],
             'costumes': {c: {'items': {'w_two200_00': 'item/w_two200_00_%s.gmpk' % v}} for c, v in (('2p', '5p1c'), ('3p', '3p1c'))}}}   # purple; dark red


def look_defaults(_r):   # every NT recipe's look (build.py applies it to Lightning, Cloud and Squall too)
    # NT's subsurface skin shader draws skin ~1.4x lighter than its texture (12 Dec, Cloud on one stage)
    _r.setdefault('skin_gain', 1.35)
    _r.setdefault('ao', 0.6)       # NT's occlusion / metal maps baked into the colour (prep.bake_maps; 16 Dec, vs NT shots)
    _r.setdefault('relief', 0.6)   # NT's normal-map detail shaded into the colour (prep.relief_shade): 012 has no normal maps
    _r.setdefault('lighting', {'preset': 'soft', 'face': 0.0, 'rim': 0.25, 'rim_width': 0.18,
                               'skip': [0] if (_r.get('lids') or {}).get('caps') else []})
    # (face 0: NT's heads are smooth as modelled; the sphere bend changed by head weight round the jaw, hard pale patches
    #  on Kain's face and a split across WoL's chin. Rim 0.55 / 0.3 lit tilted facets white)
    # (NT's form shading: the native build's live light, docs/character-lighting.md; body texture 0 is the animated eyelid
    #  texture when the recipe has lids, left unlit: lit, the open eyes showed as a pale film, WoL 16 Dec)
    _r.setdefault('metal', 0.0)    # (per fighter: darkens mid tones, so dark metal like Kain's would go black)


# ---- fighters NT has under another code (16 Dec): Tifa = NT's DLC dlc110, Gabranth = dlc120, Shantotto = ele100, Vaan = twe100
# (survey drafts; Vaan keeps his other 012 weapons: 18 weapon parts, NT has one sword for him)
TIFA_HAIR = ['bone_%d' % k for k in [*range(401, 408), *range(1050, 1061)]]   # NT's long hair and its tied end
CAST['sev110'] = {'hang': [{'part': [3, 22], 'nt': TIFA_HAIR, 'chain': ['b_hair3', 'b_hair2', 'b_hair1']}],
  'pin': {100: {'l_foarm': 1.0}, 200: {'l_foarm': 1.0}},   # the elbow guard: its own model with no bone, it stayed at her hip
  'cape': None,
  'double_sided': [17, 22, 23, 24],
  'drop': [1, 19, 21],
  'face': {'keep': [], 'part': 2, 'texture': 29},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
  'hair': {'texture': 33, 'tint': [0.12, 0.09, 0.08]},
  'lashes': [],
  'lids': {'caps': [18, 20], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'mod': {'code': 'sev110',
          'display': 'Tifa: Dissidia NT model',
          'folder': 'tifa-nt',
          'models': ['obj/p_sev110_1p.gmo', 'obj/p_sev110_1p_a.gmo', 'obj/p_sev110_1p_w.gmo', 'obj/p_sev110_2p.gmo',
                     'obj/p_sev110_2p_a.gmo', 'obj/p_sev110_3p.gmo', 'obj/p_sev110_3p_a.gmo']},
  'name': 'Tifa',
  'package': 'character/p_dlc110_1p1c/p_dlc110_1p1c.gmpk',
  'rebind': {},
  'rig': 'models/p_sev110_1p.gmo',
  'skin': 'nt',
  'tags': {},
  'tex': 4096,
  # her gloves: fitted as a held weapon the pair went on the right hand. No 'weapons': wep0 is her EX gloves, NT has none
  'wear': ['item/w_dlc110_00.gmpk']}

CAST['gst100'] = {'cape': None,
  'left': ('m_wep', 'wep2', 'wep1'),   # what NT leaves in her place when she is beaten: its bone, its part; her staff's part
  'double_sided': [20, 21, 22],
  'drop': [200],
  'face': {'keep': [], 'part': 14, 'texture': 16},
  'g1m': {'body': 1, 'extra': [2], 'skeleton': 0},
  'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
  'hair': {'texture': 20, 'tint': [0.75, 0.6, 0.35]},
  'lashes': [],
  'lids': {'caps': [18], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'mod': {'code': 'gst100',
          'display': 'Shantotto: Dissidia NT model',
          'folder': 'shantotto-nt',
          'models': ['obj/p_gst100_1p.gmo', 'obj/p_gst100_1p_a.gmo', 'obj/p_gst100_1p_w.gmo', 'obj/p_gst100_2p.gmo',
                     'obj/p_gst100_2p_a.gmo', 'obj/p_gst100_3p.gmo', 'obj/p_gst100_3p_a.gmo']},
  'name': 'Shantotto',
  'package': 'character/p_ele100_1p1c/p_ele100_1p1c.gmpk',
  'rebind': {},
  'rig': 'models/p_gst100_1p.gmo',
  'skin': 'nt',
  'tags': {},
  'tex': 4096,
  'weapons': {'one_sheet': True, 'items': {'w_ele100_00': 'item/w_ele100_00.gmpk',
                        'w_ele100_01': 'item/w_ele100_01.gmpk',
                        'w_ele100_02': 'item/w_ele100_02.gmpk'},
              'slots': [('best', 'wep0'), ('best', 'wep1'), ('best', 'wep2')],
              'costumes': {'3p': {'items': {'w_ele100_00': 'item/w_ele100_00_4p1c.gmpk'}}}}}

CAST['gst120'] = {'cape': None,
  'double_sided': [12, 14, 15, 16],
  'drop': [9, 13, 203, 205, 207, 209, 211, 213, 215],
  'face': {'keep': [], 'part': 5, 'texture': 16},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'girth': {'Arm': 1.25, 'Shoulder': 1.25},   # bare arms, 14% longer on this skeleton: thicker to match (the sleeved costumes: not)
  'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
  'hair': {'texture': 20, 'tint': [0.72, 0.65, 0.5]},
  'lashes': [],
  'lids': {'caps': [11], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'mod': {'code': 'gst120',
          'display': 'Vaan: Dissidia NT model',
          'folder': 'vaan-nt',
          'models': ['obj/p_gst120_1p.gmo', 'obj/p_gst120_1p_a.gmo', 'obj/p_gst120_1p_w.gmo', 'obj/p_gst120_2p.gmo',
                     'obj/p_gst120_2p_a.gmo', 'obj/p_gst120_3p.gmo', 'obj/p_gst120_3p_a.gmo']},
  'name': 'Vaan',
  'package': 'character/p_twe100_1p1c/p_twe100_1p1c.gmpk',
  'rebind': {},
  'rig': 'models/p_gst120_1p.gmo',
  'shoulders': True,
  'skin': 'nt',
  'tags': {},
  'tex': 4096,
  'weapons': {'items': {'w_twe100_00': 'item/w_twe100_00.gmpk'}, 
              'slots': [('fit', 'wep0', 'w_twe100_00'),               # the sword NT has of his 18 weapons
                        *[('retail', s) for s in ('wep14', 'wep15', 'wep16')]],   # retail's, on the sword's texture
              'costumes': {'2p': {}, '3p': {}}}}                      # (each with its own colours of those three)

CAST['gst200'] = {'cape': {'chain': [], 'parts': [4], 'top': 0.15},
  'double_sided': [5, 6, 7, 10],
  'drop': [2, 8, 9, 12, 14],
  'face': {'keep': [], 'part': 0, 'texture': 34},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'grip': {'fingers': [0, 55, 35], 'thumb': [0, 25]},
  'hair': {'texture': 38, 'tint': [0.7, 0.58, 0.38]},
  'lashes': [],
  'lids': {'caps': [11, 13], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'mod': {'code': 'gst200',
          'display': 'Gabranth: Dissidia NT model',
          'folder': 'gabranth-nt',
          'models': ['obj/p_gst200_1p.gmo', 'obj/p_gst200_1p_a.gmo', 'obj/p_gst200_1p_w.gmo', 'obj/p_gst200_2p.gmo',
                     'obj/p_gst200_2p_a.gmo', 'obj/p_gst200_3p.gmo', 'obj/p_gst200_3p_a.gmo']},
  'name': 'Gabranth',
  'joined': ('bone_57', 'wep2', ('wep0', 'wep1')),   # NT's bone of the joined swords, 012's part for them, those for the single ones
  'hard_wrist': True,   # (his lower hand on the joined blades is turned half round)
  'package': 'character/p_dlc120_1p1c/p_dlc120_1p1c.gmpk',
  'rebind': {},
  'rig': 'models/p_gst200_1p.gmo',
  'skin': 'nt',
  'tags': {},
  'tex': 4096,
  'weapons': {'one_sheet': True, 'items': {'w_dlc120_00': 'item/w_dlc120_00.gmpk',
                        'w_dlc120_01': 'item/w_dlc120_01.gmpk',
                        'w_dlc120_02': 'item/w_dlc120_02.gmpk'},
              # wep2: the joined swords, the big blade at retail's end
              'slide': ('wep2',), 'seat_handle': ('wep0', 'wep1'),   # (the two are held end to end in his lines before a fight)
              'slots': [('best', 'wep0'), ('best', 'wep1'), ('fit', 'wep2', 'w_dlc120_02', (False, 0))]}}

for _r in CAST.values():
    look_defaults(_r)

# ---- NT's own forms for the 012 EX Mode / second form model sections (build.py 'ex': {section: recipe fields}, the
# section worked on swapped in, charmod_gmo.swap_section). Fighters with no NT form get the main NT body there.
_PACKAGE_KEYS = ('tex_gain', 'girth', 'bind', 'pin', 'cards', 'bone_map', 'hang', 'retail_skin', 'cutout', 'rigid', 'anchor', 'attach', 'carry', 'cloth', 'loose_from', 'wear', 'wrap', 'cloth_smooth', 'swing', 'ride', 'straight', 'skirt', 'coil', 'hue', 'colours', 'covered', 'plug')   # tuned on the main package's texture / part / bone numbers
_FORM_KEYS = ('package', 'g1m', 'grip', 'double_sided', 'drop', 'hair', 'face', 'lashes', 'lids', 'tags', 'rebind', 'cape')


def _form(code, **kw):
    """a form recipe from the survey draft fields"""
    d = dict(grip={'fingers': [0, 55, 35], 'thumb': [0, 25]}, tags={}, rebind={}, cape=None, lashes=[],
             package='character/p_%s_1p1c/p_%s_1p1c.gmpk' % (code, code), **{k: {} for k in _PACKAGE_KEYS})   # (not the main
    d.update(kw)                                                 # body's: the Sage's robe rode on his hat by the Knight's `ride`)
    return d


TERRA_TRANCE = _form('six101', g1m={'skeleton': 0, 'body': 1, 'extra': [2]},
    double_sided=[5, 9, 10, 11, 12, 13, 14, 15, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36,
                  37, 38, 39, 40, 41, 42, 43, 44, 45, 48],
    drop=[16, 47, 200], hair={'texture': 18, 'tint': [0.72, 0.56, 0.62]}, face={'texture': 12, 'part': 2, 'keep': []},
    lashes=[48], lids={'caps': [6], 'line': 0.6, 'ink': 0.35, 'lift': 0.9}, glow={'glow': 0.8, 'glow_colour': '#c060ff'})
# G1M 2: the big curved shoulder horns of the NT reference (G1M 3 is a rounder variant)
CECIL_DARK_KNIGHT = _form('for101', g1m={'skeleton': 0, 'body': 1, 'extra': [2]}, double_sided=[], drop=[200],
    hair={'texture': None, 'tint': [1.0, 1.0, 1.0]}, face={'texture': 12, 'part': 1, 'keep': []},
    lids={'caps': [], 'line': 0.6, 'ink': 0.35, 'lift': 0.9}, tags={101: 'bone_407'})
ZIDANE_TRANCE = _form('nin101', hang=_tail(0, 18), g1m={'skeleton': 0, 'body': 1, 'extra': [2]}, double_sided=[20, 21, 22, 23, 24, 25, 26, 35],
    drop=[4, 28, 29, 30, 31, 32, 33, 34, 200], hair={'texture': 32, 'tint': [0.72, 0.56, 0.62]},
    face={'texture': 28, 'part': 1, 'keep': []}, lids={'caps': [19], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
    glow={'glow': 0.8, 'glow_colour': '#ff50d0'})
KUJA_TRANCE = _form('nin201', g1m={'skeleton': 0, 'body': 1, 'extra': [2]}, double_sided=[29, 30, 31, 32, 33, 34],
    drop=[11, 21, 22, 23, 26, 28, 200], hair={'texture': 35, 'tint': [0.60, 0.10, 0.12]},   # red (0.75 0.62 0.66 came out white)
    cloth=[13], cloth_smooth=30,   # the ragged skirt: split between hip, legs and cloth bones it stretched into flat sheets
    face={'texture': 26, 'part': 6, 'keep': []}, lids={'caps': [25, 27], 'line': 0.6, 'ink': 0.35, 'lift': 0.9},
    glow={'glow': 0.8, 'glow_colour': '#ff2850'})
ONION_NINJA = _form('thr101', g1m={'skeleton': 0, 'body': 1, 'extra': [2]},
    ride={26: 8},      # the scarf's fringe with the scarf (a thread lay on the chest's bone and floated off)
    double_sided=[14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24], drop=[25, 200],      # (0 = the face, 6 = the red mask)
    hair={'texture': 20, 'tint': [0.465, 0.36, 0.24]}, face={'texture': 16, 'part': 0, 'keep': []},
    lids={'caps': [10, 12], 'line': 0.6, 'ink': 0.35, 'lift': 0.9}, tags={9: 'bone_2'})
ONION_SAGE = _form('thr102', g1m={'skeleton': 0, 'body': 1, 'extra': [2]},
    double_sided=[3, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35], drop=[200],
    hair={'texture': 12, 'tint': [0.465, 0.36, 0.24]}, face={'texture': 8, 'part': 0, 'keep': []},
    lids={'caps': [19, 21], 'line': 0.6, 'ink': 0.35, 'lift': 0.9})

CAST['six100']['ex'] = {1: TERRA_TRANCE}
CAST['nin100']['ex'] = {1: ZIDANE_TRANCE}
CAST['two200']['lean'] = ('mant', '^b_hair')                     # his long hair too: retail's lies level at rest, NT's hangs through his capes
# his long hair: NT's streams out behind him at rest, retail's hangs down his back (and the game swings it from there)
CAST['nin200']['repose'] = KUJA_TRANCE['repose'] = [{'nt': ['bone_415', 'bone_416', 'bone_417', 'bone_1000', 'bone_1001', 'bone_1002', 'bone_1003'],
                                                    'mid': 'bone_1001', 'game': ('b_hair2', 'b_hair1')}]
CAST['nin200']['ex'] = {1: KUJA_TRANCE}
CAST['nin200']['scene_items'] = {'m_wep%d_c' % i: 'bone_%d' % (59 + i) for i in range(5)}     # his orbs (NT has eight)
CAST['thr100']['ex'] = {1: ONION_NINJA, 2: ONION_SAGE}    # 012 section 1 = Ninja (red), 2 = Sage (white), checked against retail
# 012 Cecil: section 0 Dark Knight, section 1 Paladin; NT for100 is the Paladin, for101 the Dark Knight
CAST['for100']['ex'] = {1: {k: CAST['for100'][k] for k in _FORM_KEYS}}
CAST['for100'].update({k: v for k, v in CECIL_DARK_KNIGHT.items()})

# 012 Firion's EX Mode: yellow and red on his armour, a bluer cape (picture 4) = NT's second colours, that cape turned blue
CAST['two100']['ex'] = {1: {'colours': '1p2c', 'hue': ((38, 70), 225, (4,))}}
# 012 Shantotto's: the black coat with purple trims
CAST['gst100']['ex'] = {1: {'colours': '1p3c', 'hue': ((0, 70), 272, (0, 4))}}
# 012 Gabranth's: the judge's helmet (NT's item 03; 04 is it broken), over his hair (parts 5, 7, 9)
CAST['gst200']['ex'] = {1: {'wear': [('item/w_dlc120_03_1p1c.gmpk', 'bone_12')], 'drop': CAST['gst200']['drop'] + [5, 7]}}

# eht110 is not Laguna: NT has no Laguna (one of the three veterans it left out); its eht110 package is a winged woman in a long
# skirt (Rinoa's look), so 012's Laguna keeps his retail model
del CAST['eht110']
# ---- NT outfits (2p1c / 3p1c) for the 012 costume files and their sections (build.py 'costumes': {'2p': {section:
# recipe fields}}), from `python -m ntmod.survey <code>_<N>p` drafts. g1m extra: the main recipe's outfit set when the
# outfit has both (G1M 2 and 3 are alternatives, nt-models.md).
OUTFIT = {}
OUTFIT['dlc110_2p'] = {'hang': [{'part': 17, 'nt': TIFA_HAIR, 'chain': ['b_hair3', 'b_hair2', 'b_hair1']}],
  'wear': ['item/w_dlc110_00_2p1c.gmpk'],
  'cape': {'chain': [], 'parts': [11], 'top': 0.15},
  'double_sided': [12, 17, 18, 19],
  'drop': [2, 14, 16, 200],
  'face': {'keep': [], 'part': 3, 'texture': 33},
  'g1m': {'body': 1, 'extra': [2], 'skeleton': 0},
  'hair': {'texture': 37, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [13, 15], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_dlc110_2p1c/p_dlc110_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['dlc120_2p'] = {'cape': None,
  'double_sided': [17, 22, 23, 24],
  'drop': [2, 19, 21, 25, 26],
  'face': {'keep': [], 'part': 0, 'texture': 34},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 38, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [18, 20], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_dlc120_2p1c/p_dlc120_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['eht100_2p'] = {'cape': None,
  'double_sided': [11, 12, 13, 14, 15, 16, 17, 18, 19, 21, 23, 27],
  'drop': [4, 20, 22, 24, 25, 26, 200, 203],
  'face': {'keep': [], 'part': 2, 'texture': 16},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 20, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [7, 9], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_eht100_2p1c/p_eht100_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['eht100_3p'] = {'cape': None,
  'double_sided': [35, 36],
  'drop': [26, 30],
  'face': {'keep': [], 'part': 28, 'texture': 24},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 28, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [31, 33], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_eht100_3p1c/p_eht100_3p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['eht200_2p'] = {'cape': None,
  'skirt': [{'parts': [4], 'bones': 'cuffs', 'legs': 0.7, 'dye': True}],
  'pin': {100: {'head': 1.0}, 101: {'head': 1.0}, 103: {'head': 1.0}},   # the headdress: its own model with no bone, it stayed at her hip
  'double_sided': [11, 12],
  'drop': [8, 10, 203],
  'face': {'keep': [], 'part': 2, 'texture': 21},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 25, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [7, 9], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_eht200_2p1c/p_eht200_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['ele100_2p'] = {'cape': None,
  'double_sided': [16, 17, 18],
  'drop': [12, 15, 200],
  'face': {'keep': [], 'part': 10, 'texture': 16},
  'g1m': {'body': 1, 'extra': [2], 'skeleton': 0},
  'hair': {'texture': 20, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [13], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_ele100_2p1c/p_ele100_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['ele100_3p'] = {'cape': None,
  'double_sided': [13, 14, 15],
  'drop': [],
  'face': {'keep': [], 'part': 6, 'texture': 20},
  'g1m': {'body': 1, 'extra': [2], 'skeleton': 0},
  'hair': {'texture': 24, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [11], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_ele100_3p1c/p_ele100_3p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['fiv100_2p'] = {'cape': {'chain': [], 'parts': [8], 'top': 0.15}, 'cloth': [8], 'loose_from': ('wep16', 'wep17'),
  'double_sided': [13, 14, 15, 16, 17, 18, 19, 20, 21, 24],
  'drop': [22, 23, 25, 202],
  'face': {'keep': [], 'part': 5, 'texture': 27},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 31, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [9, 11], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_fiv100_2p1c/p_fiv100_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['fiv100_3p'] = {'cape': None,
  'double_sided': [11, 13],
  'drop': [10, 207],
  'face': {'keep': [], 'part': 8, 'texture': 33},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 16, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [12], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_fiv100_3p1c/p_fiv100_3p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['fiv200_2p'] = {'cape': {'chain': [], 'parts': [10, 11, 13, 14, 15, 17, 18], 'top': 0.15},
  'double_sided': [],
  'drop': [12, 16],
  'face': {'keep': [], 'part': 204, 'texture': 0},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': None, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_fiv200_2p1c/p_fiv200_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['for100_2p'] = {'cape': {'chain': [], 'parts': [8], 'top': 0.15},
  'double_sided': [13],
  'drop': [7, 202, 203, 204, 207, 208, 212],
  'face': {'keep': [], 'part': 5, 'texture': 25},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 12, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [9, 11], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_for100_2p1c/p_for100_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['for101_2p'] = {'cape': None,
  'double_sided': [],
  'drop': [203, 205],
  'face': {'keep': [], 'part': 208, 'texture': 12},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': None, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_for101_2p1c/p_for101_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['for110_2p'] = {'cape': {'chain': [], 'parts': [13, 14, 15], 'top': 0.15},
  'double_sided': [11, 12, 14, 15],
  'drop': [8, 10, 204],
  'face': {'keep': [], 'part': 3, 'texture': 20},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 24, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [7, 9], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_for110_2p1c/p_for110_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['for110_3p'] = {'cape': {'chain': [], 'parts': [10, 11, 12, 13, 21, 22], 'top': 0.15},
  'double_sided': [19, 20, 22],
  'drop': [16, 18, 200],
  'face': {'keep': [], 'part': 7, 'texture': 28},
  'g1m': {'body': 1, 'extra': [2], 'skeleton': 0},
  'hair': {'texture': 32, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [15, 17], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_for110_3p1c/p_for110_3p1c.gmpk',
  'hang': [{'part': 12, 'bone': 'b_turban'}],   # the turban tail: out behind him at rest (NT's cloth sim drops it), retail's hangs
  'rebind': {},
  'tags': {}}
OUTFIT['for110_3p']['grip'] = {**CAST['for110']['grip'], 'wrap': {'LeftHand': {**CAST['for110']['grip']['wrap']['LeftHand'], 'firm': True}}}   # (no claws)
OUTFIT['for110_2p']['grip'] = CAST['for110']['grip']       # (his EX form, outfit 3's too: claws)
OUTFIT['for200_2p'] = {'wrap': [{'part': 1, **GOLBEZ_CAPE}], 'cape': {'chain': [], 'parts': [1], 'top': 0.15},
  'double_sided': [],
  'drop': [],
  'face': {'keep': [], 'part': 200, 'texture': 8},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': None, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_for200_2p1c/p_for200_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['nin100_2p'] = {'cape': None,
  'double_sided': [14, 15, 16, 17, 19, 21, 22],
  'drop': [8, 18, 20, 203, 205, 210],
  'face': {'keep': [], 'part': 5, 'texture': 24},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 28, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [12], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_nin100_2p1c/p_nin100_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['nin100_3p'] = {'hang': _tail(41, 42), 'cape': {'chain': [], 'parts': [41, 42], 'top': 0.15},
  'double_sided': [47, 48, 49, 50, 53],
  'drop': [39, 51, 52, 54, 205],
  'face': {'keep': [], 'part': 36, 'texture': 29},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 33, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [46], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_nin100_3p1c/p_nin100_3p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['nin101_2p'] = {'hang': _tail(0, 18), 'cape': None,
  'double_sided': [20, 21, 22, 23, 24, 25, 26, 35],
  'drop': [4, 28, 29, 30, 31, 32, 33, 34, 200],
  'face': {'keep': [], 'part': 1, 'texture': 28},
  'g1m': {'body': 1, 'extra': [2], 'skeleton': 0},
  'hair': {'texture': 32, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [19], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_nin101_2p1c/p_nin101_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['nin101_3p'] = {'hang': _tail(45, 46), 'cape': {'chain': [], 'parts': [45, 46], 'top': 0.15},
  'double_sided': [73, 74, 75, 76, 77, 78, 79, 85, 86],
  'drop': [43, 80, 81, 82, 83, 84, 200],
  'face': {'keep': [], 'part': 40, 'texture': 44},
  'g1m': {'body': 1, 'extra': [2], 'skeleton': 0},
  'hair': {'texture': 48, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [69, 71], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_nin101_3p1c/p_nin101_3p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['nin200_2p'] = {'cape': None,
  'double_sided': [21, 22],
  'drop': [14, 18, 20],
  'face': {'keep': [], 'part': 12, 'texture': 21},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 25, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [17, 19], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_nin200_2p1c/p_nin200_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['nin201_2p'] = {'cape': None,
  'double_sided': [29, 30, 31, 32, 33, 34],
  'drop': [11, 21, 22, 23, 26, 28, 200],
  'face': {'keep': [], 'part': 6, 'texture': 26},
  'g1m': {'body': 1, 'extra': [2], 'skeleton': 0},
  'hair': {'texture': 35, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [25, 27], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_nin201_2p1c/p_nin201_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['one100_2p'] = {'ride': {1: 5},   # the bead chain and feather, on the apron they hang in front of
  'cape': None,
  'double_sided': [13, 14, 15, 17],
  'drop': [8, 16, 205],
  'face': {'keep': [], 'part': 6, 'texture': 16},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 20, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [9, 11], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_one100_2p1c/p_one100_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['one100_3p'] = {'cape': {'chain': [], 'parts': [4, 5, 6], 'top': 0.15},
  'double_sided': [7, 8, 9, 11],
  'drop': [3, 10, 203, 206, 247],
  'face': {'keep': [], 'part': 1, 'texture': 48},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 52, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [12, 14], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_one100_3p1c/p_one100_3p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['one200_2p'] = {'cape': {'chain': [], 'parts': [5], 'top': 0.15},
  'double_sided': [],
  'drop': [],
  'face': {'keep': [], 'part': 106, 'texture': 12},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': None, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_one200_2p1c/p_one200_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['sev100_2p'] = {'hang': [{'part': 0, 'nt': ['bone_%d' % b for b in range(1228, 1240)], 'chain': ['belt1b', 'belt1a'], 'host': 'hip'}],
  # the belt's loose end: retail's belt1 is that strap (nearest-bone weights took it bit by bit from belt, skirt and toe: a zigzag)
  'cape': None,
  'double_sided': [18, 19],
  'drop': [],
  'face': {'keep': [], 'part': 11, 'texture': 8},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 16, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [14, 16], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_sev100_2p1c/p_sev100_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['sev100_3p'] = {'cape': {'chain': [], 'parts': [24], 'top': 0.15},
  'double_sided': [26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 45, 49, 51, 54, 55, 56, 57],
  'drop': [23, 46, 47, 48, 50, 52, 53, 201],
  'face': {'keep': [], 'part': 20, 'texture': 34},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 39, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [25], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_sev100_3p1c/p_sev100_3p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['sev200_2p'] = {'cape': None,
  'double_sided': [17, 22],
  'drop': [19, 21],
  'face': {'keep': [], 'part': 10, 'texture': 25},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 29, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [18, 20], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_sev200_2p1c/p_sev200_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['sev200_3p'] = {'cape': None,
  'double_sided': [8, 9, 10, 11, 12],
  'drop': [5, 7, 207],
  'face': {'keep': [], 'part': 0, 'texture': 29},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 33, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [4, 6], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_sev200_3p1c/p_sev200_3p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['six100_2p'] = {'pin': {8: {'r_cloth2a': 1.0}},   # the sash tip: on retail's sash end bone (half of it stayed on her hip)
  'cape': {'chain': [], 'parts': [7, 8, 9, 20, 21, 22, 23, 24, 25, 26], 'top': 0.15},
  'double_sided': [11, 12, 13, 14, 15, 20, 21, 22, 23, 24, 25, 26],
  'drop': [16, 17, 18, 19],
  'face': {'keep': [], 'part': 4, 'texture': 20},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 24, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [10], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_six100_2p1c/p_six100_2p1c.gmpk',
  'rebind': {},
  'tags': {7: 'bone_2', 8: 'bone_2'}}
OUTFIT['six100_3p'] = {'cape': {'chain': [], 'parts': [27, 28, 44, 45, 46, 47, 48, 49, 50, 51, 52, 53, 54], 'top': 0.15},
  'double_sided': [31, 32, 33, 34, 35, 38, 48, 49, 50, 51, 52, 53, 54],
  'drop': [37, 39, 40, 41, 42, 201, 203, 211, 212],
  'face': {'keep': [], 'part': 20, 'texture': 25},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 29, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [30], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_six100_3p1c/p_six100_3p1c.gmpk',
  'rebind': {},
  'tags': {44: 'bone_10', 45: 'bone_2', 47: 'bone_2'}}
OUTFIT['six101_2p'] = {'cape': None,
  'double_sided': [5, 9, 10, 11, 12, 13, 14, 15, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34,
                   35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 48],
  'drop': [16, 47, 200],
  'face': {'keep': [], 'part': 2, 'texture': 12},
  'g1m': {'body': 1, 'extra': [2], 'skeleton': 0},
  'hair': {'texture': 18, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [48],
  'lids': {'caps': [6], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_six101_2p1c/p_six101_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['six101_3p'] = {'cape': None,
  'double_sided': [5, 9, 10, 11, 12, 13, 14, 15, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34,
                   35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 48],
  'drop': [16, 47, 200],
  'face': {'keep': [], 'part': 2, 'texture': 12},
  'g1m': {'body': 1, 'extra': [2], 'skeleton': 0},
  'hair': {'texture': 18, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [48],
  'lids': {'caps': [6], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_six101_3p1c/p_six101_3p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['six200_2p'] = {'cape': {'chain': [], 'parts': [21, 22, 36, 37], 'top': 0.15},
  'double_sided': [27],
  'drop': [3, 34, 35],
  'face': {'keep': [], 'part': 0, 'texture': 24},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 28, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [23, 25], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_six200_2p1c/p_six200_2p1c.gmpk',
  'rebind': {},
  'tags': {11: 'bone_2312', 13: 'bone_2313', 36: 'bone_10', 37: 'bone_10'}}
OUTFIT['six200_3p'] = {'cape': {'chain': [], 'parts': [11, 12, 13, 32], 'top': 0.15},
  'double_sided': [19, 20, 21, 22, 23, 24, 25, 32],
  'drop': [8, 26, 27, 28, 29, 30, 31],
  'face': {'keep': [], 'part': 5, 'texture': 29},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 33, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [15, 17], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_six200_3p1c/p_six200_3p1c.gmpk',
  'rebind': {},
  'tags': {}}
_plume(OUTFIT['six200_2p'], 'item/w_six200_00_2p1c.gmpk', 2)
_plume(OUTFIT['six200_3p'], 'item/w_six200_00.gmpk', 3, cards=True)   # his EX form: the feathers (outfit 3's own is a ball with ribbons)
OUTFIT['six200_3p']['hang'] += [{'part': [32], 'chain': ['b_hair2'], 'top': 0.15},     # his ponytail and the loincloth's front stood
                                {'part': [12], 'chain': ['f_cloth1a'], 'top': 0.15, 'host': 'hip'}]   # straight out (NT simulates them)
OUTFIT['six200_3p']['cloth_smooth'] = 25
OUTFIT['six200_3p']['attach'] = [11]        # the loincloth's back came off the wrap round his waist in the EX pose
OUTFIT['six200_3p']['bind'] = [{'bones': {k: v for s, d in (('l', 0), ('r', 1)) for k, v in (
    ('bone_%d' % (3000 + d), s + '_wing2b'), ('bone_%d' % (3002 + d), s + '_wing2a'), ('bone_%d' % (3008 + d), s + '_wing1a'),
    ('bone_%d' % (3050 + d), s + '_wing3b'), ('bone_%d' % (3052 + d), s + '_wing3a'))},
    'turn': {'bone_3004': 24, 'bone_3005': -24}}]            # (the long lower feathers up towards retail's)
# Sephiroth's EX: the wing, the coat's eight strips (top half / lower half of retail's cloth) and the collar on the chest
OUTFIT['sev200_2p']['bind'] = [
    {'bones': {'bone_456': 'r_wing3', 'bone_460': 'r_wing2', 'bone_462': 'r_wing1', 'bone_465': 'r_wing1'},
     'turn': {'bone_462': 10, 'bone_465': 10, 'bone_463': 12, 'bone_466': 15, 'bone_464': 15, 'bone_467': 20}},
    {'bones': {**{'bone_%d' % b: (g + 'b', g + 'a', 1.0, 0.7) for b, g in ((1400, 'r_cloth1'), (1406, 'r_cloth2'), (1412, 'r_cloth2'),
                                                                        (1436, 'l_cloth2'), (1442, 'l_cloth2'), (1448, 'l_cloth1'))},
               **{'bone_%d' % b: ('b_cloth2', 'b_cloth1', 1.0, 0.7) for b in (1418, 1424, 1430)}}, 'smooth': 25},
    {'bones': {'bone_%d' % b: 'chest' for b in (341, 342, 343, 344, 345, 1352, 1353)}, 'smooth': 0}]
OUTFIT['ten100_2p'] = {'cape': {'chain': [], 'parts': [12], 'top': 0.15},
  'double_sided': [15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30],
  'drop': [201, 203, 206, 208, 209, 214, 218, 219, 220, 221, 223, 224, 226, 228, 230, 232, 233, 236, 237, 239, 240, 241,
           242, 244, 245, 247],
  'face': {'keep': [], 'part': 1, 'texture': 20},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 24, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [13], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_ten100_2p1c/p_ten100_2p1c.gmpk',
  'rebind': {},
  'tags': {12: 'bone_10'}}
OUTFIT['ten110_2p'] = {'retail_skin': [2],   # the dress with its train: patches of the train's middle stayed on the hip and tore
  'ride': {9: 2},   # the feathers with the dress they are sewn on (nine of them lay on the hip)
  'cape': None,
  'double_sided': [14, 15, 16, 17, 18, 19, 20],
  'drop': [11, 13, 200],
  'face': {'keep': [], 'part': 3, 'texture': 27},
  'g1m': {'body': 1, 'extra': [2], 'skeleton': 0},
  'hair': {'texture': 31, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [10, 12], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_ten110_2p1c/p_ten110_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['ten110_3p'] = {'cape': None,
  'hang': [{'part': [18, 19, 20, 30], 'nt': ['g1_clothbone_%d' % i for i in range(12, 37)], 'lean': 16,   # the long braid, down her back
            'path': [(1.36, {'neck': 1.0}), (1.22, {'waist': 1.0}), (1.0, {'waist': 1.0}), (0.88, {'hip': 1.0}),
                     (0.5, {'l_femur': 0.5, 'r_femur': 0.5})]}],   # (not the shins, as retail's: its end curled up when a knee bent)
  'double_sided': [26, 27, 28, 30],
  'drop': [23, 25, 200],
  'face': {'keep': [], 'part': 11, 'texture': 38},
  'g1m': {'body': 1, 'extra': [2], 'skeleton': 0},
  'hair': {'texture': 42, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [22, 24], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_ten110_3p1c/p_ten110_3p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['ten200_2p'] = {'cape': {'chain': [], 'parts': [10, 11, 12, 13], 'top': 0.15},
  'cards': {0: [0.170, 0.125, 0.095]},   # the beard (as the main package's)
  'rigid': [{'part': 101, 'bone': 'shoulder'}, {'part': 100, 'bone': 'shoulder'}],   # the pauldron (as the main package's)
  'pin': {10: {'hip': 1.0}, 11: {'hip': 1.0}},   # the right slung belt and its stud (as the main package's part 9)
  'double_sided': [18, 19, 20, 22],
  'drop': [15, 17, 21],
  'face': {'keep': [], 'part': 7, 'texture': 25},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 29, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [14, 16], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_ten200_2p1c/p_ten200_2p1c.gmpk',
  'rebind': {},
  'tags': {11: 'bone_336'}}
OUTFIT['thr100_2p'] = {'cape': {'chain': [], 'parts': [9, 10, 21], 'top': 0.15},
  'ride': {13: 1},   # the waistcloth's tassels with it
  'double_sided': [18, 19, 20],
  'drop': [4, 7],
  'face': {'keep': [], 'part': 5, 'texture': 16},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 20, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [14, 16], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_thr100_2p1c/p_thr100_2p1c.gmpk',
  'rebind': {},
  'tags': {21: 'bone_10'}}
OUTFIT['thr101_2p'] = {'cape': {'chain': [], 'parts': [9], 'top': 0.15},
  'ride': {26: 8},
  'double_sided': [14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24],
  'drop': [25, 200],
  'face': {'keep': [], 'part': 0, 'texture': 25},
  'g1m': {'body': 1, 'extra': [2], 'skeleton': 0},
  'hair': {'texture': 16, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [24],
  'lids': {'caps': [10, 12], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_thr101_2p1c/p_thr101_2p1c.gmpk',
  'rebind': {},
  'tags': {9: 'bone_2'}}
OUTFIT['thr102_2p'] = {'cape': None,
  'double_sided': [3, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35],
  'drop': [200],
  'face': {'keep': [], 'part': 0, 'texture': 8},
  'g1m': {'body': 1, 'extra': [2], 'skeleton': 0},
  'hair': {'texture': 21, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [19, 21], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_thr102_2p1c/p_thr102_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['thr200_2p'] = {'cape': None,
  'double_sided': [17, 18],
  'drop': [7, 12, 14],
  'face': {'keep': [], 'part': 5, 'texture': 25},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 29, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [11, 13], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_thr200_2p1c/p_thr200_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['thr200_3p'] = {'cutout': [4, 8],   # 8: the leg markings (opaque, their ground lay in blocks over her legs)
  'bone_map': [{'nt': 'bone_72', 'game': 'head', 'fade': 0}],   # the mane: NT hangs it on the neck, and it tore off its roots as she tilts her head
  'cape': {'chain': [], 'parts': [10, 11], 'top': 0.15},
  'double_sided': [16],
  'drop': [9, 13, 15, 202, 203],
  'face': {'keep': [], 'part': 7, 'texture': 24},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 36, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [12, 14], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_thr200_3p1c/p_thr200_3p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['tht100_2p'] = {'cape': None,
  'double_sided': [8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 29, 30, 31, 32],
  'drop': [2, 5, 7, 28, 201, 202, 204, 205, 206, 209, 211, 213, 215, 216, 217, 220, 221, 223, 229],
  'face': {'keep': [], 'part': 0, 'texture': 20},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 24, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [22],
  'lids': {'caps': [4, 6], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_tht100_2p1c/p_tht100_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['tht100_3p'] = {'cape': {'chain': [], 'parts': [21, 22, 23, 24, 25, 26, 27, 28], 'top': 0.15},
  'double_sided': [33, 34, 35, 37],
  'drop': [20, 30, 32, 36],
  'face': {'keep': [], 'part': 18, 'texture': 20},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 24, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [34],
  'lids': {'caps': [29, 31], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_tht100_3p1c/p_tht100_3p1c.gmpk',
  'rebind': {},
  'tags': {23: 'bone_2', 26: 'bone_2'}}
OUTFIT['tht100_4p'] = {'cape': None,
  'double_sided': [11, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 35, 36, 37,
                   38],
  'drop': [34],
  'face': {'keep': [], 'part': 3, 'texture': 28},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 32, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [11, 13, 28],
  'lids': {'caps': [10, 12], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_tht100_4p1c/p_tht100_4p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['twe100_2p'] = {'cape': None,
  'double_sided': [10, 11, 12, 13],
  'drop': [8, 201, 210, 216, 218],
  'face': {'keep': [], 'part': 5, 'texture': 16},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 20, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [9], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_twe100_2p1c/p_twe100_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['twe100_3p'] = {'cape': {'chain': [], 'parts': [16, 17], 'top': 0.15},
  'double_sided': [19],
  'drop': [15, 201],
  'face': {'keep': [], 'part': 12, 'texture': 28},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 32, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [18], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_twe100_3p1c/p_twe100_3p1c.gmpk',
  'rebind': {},
  'tags': {16: 'bone_10', 17: 'bone_10', 102: 'bone_1200', 104: 'bone_1200', 202: 'bone_1200', 204: 'bone_1200'}}
OUTFIT['two100_2p'] = {'hang': [{'part': 21, 'chain': ['hair2', 'hair1']}],   # the ponytail (one part with the scalp: that stays)
  'cape': {'chain': [], 'parts': [13], 'top': 0.15},
  'double_sided': [19, 20, 21],
  'drop': [9, 202, 206, 208],
  'face': {'keep': [], 'part': 8, 'texture': 20},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 24, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [15, 17], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_two100_2p1c/p_two100_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['two200_2p'] = {'cape': {'chain': [], 'parts': [13, 15, 16, 24], 'top': 0.15},
  'straight': [{'part': 13, 'x': 0.42, 'z': 0.18, 'y': (1.45, 0.95)}],
  'double_sided': [13, 21, 22, 23, 24, 100],   # (13: the cape, one-sided it was not there from behind; 100: the shoulder
                                               #  mantle, open underneath: see-through from below, user 18 Dec)
  'drop': [12, 14, 18, 20, 200],          # (200: G1M 3's coat, a second copy over G1M 2's 100)
  'hang': [{'part': 24, 'bone': 'b_hair2', 'turn': False}],   # the long hair (as the main package's part 22): it stretched between head, hair and chest
  'face': {'keep': [], 'part': 10, 'texture': 20},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 28, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [17, 19], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_two200_2p1c/p_two200_2p1c.gmpk',
  'rebind': {},
  'tags': {}}
OUTFIT['two200_3p'] = {'cape': {'chain': [], 'parts': [4], 'top': 0.15},
  'straight': [{'part': 4, 'x': 0.42, 'z': 0.18, 'y': (1.45, 0.95)}],
  'double_sided': [106, 107],   # (not the cape, 4: it has its lining, under 1 cm off; doubled, purple and pink fought in blocks)
  'drop': [202, 203, 206, 207],
  'face': {'keep': [], 'part': 103, 'texture': 16},
  'g1m': {'body': 1, 'extra': [2, 3], 'skeleton': 0},
  'hair': {'texture': 12, 'tint': [1.0, 1.0, 1.0]},
  'lashes': [],
  'lids': {'caps': [], 'ink': 0.35, 'lift': 0.9, 'line': 0.6},
  'package': 'character/p_two200_3p1c/p_two200_3p1c.gmpk',
  'rebind': {},
  'tags': {}}

# 012 costume -> NT outfit, matched by eye (012 sections rendered beside NT's outfits, 16 Dec). 012 costume files: 1p
# the default (section 1+: EX Mode / second form), 2p mostly a palette of it, 3p the second costume. A section left out
# keeps the costume's main NT body (or the recipe's 'ex' form). (outfit, {fields}): fields over the outfit's (hair tint:
# NT colours the hair in its shader, so a costume whose 012 hair has another colour gets its own).
COSTUMES = {
    'one100': {'2p': {0: 'one100_3p', 1: ('one100_3p', {'colours': '3p2c'})}, '3p': {0: 'one100_2p', 1: 'one100_2p'}},          # 3p: the red armour, no helmet; 2p: (user) the ornate one
    'two100': {'3p': {0: 'two100_2p', 1: ('two100_2p', {'colours': '2p2c'})}},     # EX: the blue one
    'one200': {'2p': {0: 'one200_2p'}},                                   # (user) the silver armour
    'for200': {'2p': {0: 'for200_2p', 1: ('for200_2p', _shadow_dragon('item/w_for200_00_2p1c.gmpk', 1))}},                                   # the black armour
    'two200': {'3p': {k: ('two200_2p', {'tint': [0.75, 0.74, 0.78]}) for k in (0, 1)}},   # the black horned robe, silver hair (kept in EX)
    'thr100': {'2p': {0: ('thr100_2p', {'tint': [0.72, 0.73, 0.78]}),    # blue / silver hair, and its Ninja and Sage
                      1: 'thr101_2p', 2: ('thr102_2p', {'tint': [0.72, 0.73, 0.78]})}},
    'thr200': {'3p': {0: ('thr200_2p', {'tint': [0.85, 0.84, 0.86]})}},   # white
    'for100': {'3p': {0: 'for101_2p', 1: 'for100_2p'}},                  # black Dark Knight, white Paladin
    'for110': {'3p': {0: ('for110_3p', {'tint': [0.74, 0.62, 0.40]}), 1: ('for110_2p', {'colours': '2p2c', 'tint': [0.74, 0.62, 0.40]})}},  # the hooded traveller (blond)
    'fiv100': {'2p': {0: 'fiv100_3p'}, '3p': {0: 'fiv100_2p'}},          # 3p: the red cape; 2p: (user) the red armour
    'fiv200': {'2p': {1: ('fiv200_2p', {'colours': '2p2c'})},             # EX: the pale tree
               '3p': {0: ('fiv200_2p', {'colours': '2p3c'}), 1: ('fiv200_2p', {'hue': ((200, 262), 275, None)})}},   # black with the pale cape; EX: the purple cape
    'six100': {'2p': {0: ('six100_2p', {'tint': [0.30, 0.55, 0.36]}), 1: ('six101_3p', {'tint': [0.55, 0.78, 0.45], 'glow': {'glow': 0.8, 'glow_colour': '#70ff60'}})},   # green hair
               '3p': {0: 'six100_3p', 1: ('six101_2p', {'tint': [0.55, 0.80, 0.80], 'glow': {'glow': 0.8, 'glow_colour': '#40d8ff'}})}},   # Amano's dress, teal Trance
    # (user) 2p EX: the green Trance
    'six200': {'3p': {0: 'six200_2p'}},                                   # Amano's green jester
    'sev100': {'2p': {0: ('sev100_2p', {'tint': [0.69, 0.60, 0.38]})}, '3p': {0: 'sev100_3p'}},          # Advent Children; (user) Kingdom Hearts
    'eht100': {'2p': {0: ('eht100_2p', {'face_sheet': False})}, '3p': {0: 'eht100_3p'}},   # 2p: the SeeD uniform (its 012
                                                                          # model has no face sheet: no face animation)
    'eht200': {'3p': {0: ('eht200_2p', {'tint': [0.10, 0.10, 0.11]})}},                                   # the black gown
    'nin100': {'2p': {0: 'nin100_2p', 1: ('nin101_2p', {'tint': [0.55, 0.62, 0.75], 'glow': {'glow': 0.8, 'glow_colour': '#70a8ff'}})},
               '3p': {0: 'nin100_3p', 1: ('nin101_3p', {'tint': [0.62, 0.52, 0.76], 'glow': {'glow': 0.8, 'glow_colour': '#a870ff'}})}},
    'nin200': {'2p': {0: 'nin200_2p', 1: ('nin201_2p', {'tint': [0.55, 0.36, 0.60], 'cloth': [13], 'cloth_smooth': 30, 'glow': {'glow': 0.8, 'glow_colour': '#b050ff'}})}},   # (user) hat and coat; purple Trance
    'ten100': {'2p': {0: 'ten100_2p'}},
    'ten110': {'2p': {0: 'ten110_3p'}, '3p': {0: 'ten110_2p'}},          # (user) FFX-2; the wedding dress
    'sev200': {'3p': {0: 'sev200_3p'}},                                   # (user) Safer
    'gst130': {'2p': {0: 'tht100_2p'}, '3p': {0: 'tht100_3p'}, '5p': {0: 'tht100_4p'}},   # (user) white; black armour; the dress
                                                                          # as a new look (NEW_LOOKS)
    'ten200': {'2p': {0: 'ten200_2p'}},
    'sev110': {'2p': {0: 'dlc110_2p'}},                                   # Advent Children
    'gst100': {'2p': {0: 'ele100_3p', 1: ('ele100_3p', {'colours': '3p3c'})}, '3p': {0: 'ele100_2p', 1: 'ele100_2p'}},          # (user) white; brown
    'gst120': {'2p': {0: 'twe100_3p'}, '3p': {0: 'twe100_2p'}},          # (user); the white shirt
    'gst200': {'3p': {0: 'dlc120_2p', 1: 'dlc120_2p'}},                                   # unmasked, in the judge's coat
}
# NT outfits left over once the 012 costumes are taken (user, 16 Dec: "add it as a new skin"): a new look of the fighter, built
# as DLC (build.dlc_looks: the game reads DLC costume N as look N + 3, P_<CODE>_<N+3>P). {code: {look: (player DLC slot,
# assist DLC slot)}}; look 4 is the retail DLC's where the fighter has one, and slots 1-54 hold the retail DLC except
# 26-34 and 37-38.
NEW_LOOKS = {'gst130': {'5p': (26, 27)}}
# NT's other form for an EX Mode section where 012 has one (the section otherwise keeps the main NT body)
EX_OUTFITS = {'one100': 'one100_3p', 'one200': 'one200_2p', 'fiv200': 'fiv200_2p', 'two200': 'two200_3p', 'thr200': 'thr200_3p', 'for110': ('for110_2p', {'tint': [0.74, 0.62, 0.40]}), 'six200': 'six200_3p', 'sev200': 'sev200_2p'}


def outfit(name, base, **kw):
    """OUTFIT[name] as recipe fields over base (the recipe or form it stands in for): base's outfit set (G1M 2 or 3) when
    the outfit has both, base's hair tint unless given"""
    import copy
    d = copy.deepcopy(OUTFIT[name])
    ex = (base.get('g1m') or {}).get('extra')
    if d['g1m'].get('extra') == [2, 3] and ex and set(ex) <= {2, 3}:
        d['g1m']['extra'] = list(ex)
    tint = kw.pop('tint', None) or ((base.get('hair') or {}).get('tint') if d['hair'].get('texture') is not None else None)
    if tint:
        d['hair']['tint'] = list(tint)
    d.update({k: {} for k in _PACKAGE_KEYS if k not in d})   # (not the base's: its package's numbers)
    d.update(kw)
    return d


def resolve_costumes(r):
    """the recipe's 'costumes' ({'2p': {section: recipe fields}}) and EX forms from COSTUMES / EX_OUTFITS by its 012 code"""
    code = r['mod']['code']
    if code in EX_OUTFITS:
        name, kw = v if isinstance(v := EX_OUTFITS[code], tuple) else (v, {})
        r.setdefault('ex', {})[1] = outfit(name, r, **kw)
    out = {}
    for c, secs in (COSTUMES.get(code) or {}).items():
        out[c] = {}
        for k, v in secs.items():
            name, kw = v if isinstance(v, tuple) else (v, {})
            out[c][k] = outfit(name, r if k == 0 else ((r.get('ex') or {}).get(k) or r), **kw)
    if out:
        r['costumes'] = out
    if code in NEW_LOOKS:
        r['new_looks'] = dict(NEW_LOOKS[code])
    return r
