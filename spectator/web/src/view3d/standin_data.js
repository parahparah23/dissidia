// Per-character DATA for the ORIGINAL stand-in figures (see figures.js): proportions, hair / headgear, outfit
// silhouette, colours and weapon type, hand-made from primitives, nothing taken from game files or fan models. s =
// scale (1 = 1.8 m, matched to the real model's body height), w = build width, fem, bulk = chest, o = {leg, torso, arm,
// shoulder} stretches, headS = head scale.
//
// pal = colours; c2 / c3 override them for costumes 2 / 3. Other keys name parts (hair, helm, skirt, cape, wings,
// weapon and off {t ...}, etc.).
export const STANDINS = {
  // Warrior of Light: dark blue-violet plate with gold trim, tall gold horns on an open helm, cream cape, kite shield
  1: { s: 1.096, w: 1.05, pal: { skin: 0xf0cfb4, metal: 0x2e3166, main: 0x2e3166, sub: 0x262850, acc: 0xd9b24a, cape: 0xeee6cc, boot: 0x2e3166, blade: 0xe8eefc, glove: 0x2e3166, gold: 0xd9b24a },
    c2: { metal: 0x8a3428, main: 0x8a3428, sub: 0x5a2420, glove: 0x8a3428, boot: 0x6a2a20, cape: 0xd8c8a0 }, c3: { metal: 0xb32a24, main: 0xb32a24, sub: 0x3a2a2a, glove: 0xb32a24, boot: 0x9a2420, cape: 0x6a1a18, acc: 0xe0c060 },
    helm: 'helm', ho: { face: 1, tall: 0.42, tallC: 'gold', crest: 'gold' }, plate: 1, plateTrim: 'gold', pads: 'round', padC: 'metal', sleeves: 'metal', legs: 'armor', boots: 'mid', glove: 1,
    cape: { len: 0.95, w: 0.4, w2: 0.7, lining: 0xd8cfb0 }, loin: { len: 0.42, c: 0xeee6cc, back: 0.5 }, shield: { c: 0x2e3166, c2: 0xd9b24a, rim: 0xd9b24a, r: 0.22, tall: 1.6, seg: 6 }, weapon: { t: 'sword', len: 0.9, blade: 0xe8eefc, guard: 0xd9b24a } },
  // Garland: towering silver-grey plate, huge horned great helm, violet cape, a giant segmented blade
  2: { s: 1.4, w: 1.5, bulk: 1.15, o: { shoulder: 1.2 }, pal: { metal: 0x8e98a6, main: 0x6a7282, sub: 0x3a3e4a, acc: 0x2a2a34, cape: 0x3c2c70, hornc: 0xc8ccd4, blade: 0xa8b4be, boot: 0x5a6270, glove: 0x6a7282, grip: 0x2a2228 },
    c2: { metal: 0xb08a4a, main: 0x8a6a3a, cape: 0x8a2420, hornc: 0xe0c070, blade: 0xc8ccd4 }, c3: { metal: 0x3a3a40, main: 0x2a2a30, cape: 0x1a1a20, hornc: 0xb8bcc8, blade: 0x8a8e98 },
    helm: 'garland', plate: 1, pads: 'spiked', padS: 1.4, sleeves: 'metal', legs: 'armor', boots: 'tall', glove: 1, cape: { len: 1.15, w: 0.55, w2: 1.0, rag: 1 }, tabard: 0x3a3e4a,
    weapon: { t: 'big', len: 1.55, wid: 0.32, tip: 'slant', blade: 0xa8b4be, spine: 0x6a7282 } },
  // Firion: silver hair under an orange bandana, silver-blue armour bits, pale blue cape, a sword in hand and more weapons on the back
  3: { s: 1.15, w: 1.0, pal: { skin: 0xf0cfb4, hair: 0xe2e2e8, main: 0x9fb4cc, sub: 0x4a5a78, acc: 0xd87a34, metal: 0xc8d4e4, cape: 0xbcd4f0, boot: 0x5a6a88, blade: 0xe0e8f4, glove: 0x8a5a3a },
    c2: { main: 0xc0562c, sub: 0x6a3a2a, acc: 0xe0a040, cape: 0xd06030, metal: 0xd8b070 }, c3: { main: 0xd8a8c0, sub: 0x8a6a80, cape: 0xe8c8d8, metal: 0xe0e0e8, acc: 0xc04060 },
    helm: 'band', ho: { hair: 'shaggy', bandC: 'acc', tails: 0.3, len: 0.18 }, plate: 1, plateC: 'metal', pads: 'round', sleeves: 'long', legs: 'armor', boots: 'tall', glove: 1,
    cape: { len: 0.9, w: 0.4, w2: 0.75 }, weapon: { t: 'sword', len: 0.85, wid: 0.09 }, off: { t: 'dagger', len: 0.34 } },
  // The Emperor: golden body armour, long blond hair under a spiked gold crown, a sweeping violet cape with a pink lining, a golden staff
  4: { s: 1.095, w: 0.95, pal: { skin: 0xf0d4c4, hair: 0xf0dca0, main: 0xd8b040, sub: 0xc89a30, acc: 0x7a3aa0, gold: 0xe8c050, metal: 0xd8b040, cape: 0x6c3494, boot: 0xd0a030, glove: 0xd0a030, grip: 0xc89a30 },
    c2: { main: 0x8a8ea0, sub: 0x5a5e70, gold: 0xc8ccd8, metal: 0xa8acb8, cape: 0xe8e6f0, hair: 0xe8e8f0, acc: 0x4a3a6a }, c3: { main: 0x4a2a6a, sub: 0x3a2050, cape: 0xe0dcec, hair: 0xe6e8f0, acc: 0xd8b040 },
    helm: 'crown', ho: { len: 0.6 }, chest: 'main', plate: 1, plateC: 'gold', pads: 'tall', padC: 'gold', spikeC: 'acc', sleeves: 'metal', legs: 'armor', greaveC: 'gold', boots: 'tall', glove: 1,
    cape: { len: 1.3, w: 0.5, w2: 1.25, lining: 0xe8a8d0, trim: 'gold' }, weapon: { t: 'staff', len: 1.7, shaft: 'gold', prong: 'gold' } },
  // Onion Knight: small; red tunic and puffy breeches, cream cloak, feather plume on a round helm
  5: { s: 0.812, w: 0.95, headS: 1.08, pal: { skin: 0xf0cfb4, hair: 0xd89a4a, main: 0xc0302a, sub: 0xb02820, acc: 0xe8c060, metal: 0xd8b060, hc: 0xc8a050, cape: 0xf0e6d0, boot: 0x8a5a3a, blade: 0xe8eef8, wc: 0xf8f4ec },
    c2: { main: 0x3a62c0, sub: 0x2a4a9a, cape: 0xf0f0f8, hc: 0x8aa8d8, acc: 0xe0e8f8 }, c3: { main: 0x2a2a30, sub: 0x1e1e24, cape: 0x3a3a44, hc: 0x5a5a64, hair: 0xd8d8e0, acc: 0x8a8a94 },
    helm: 'onion', ho: { wc: 'wc', plume: 0.3, plumeC: 'wc' }, baggy: 1, cape: { len: 0.55, w: 0.42, w2: 0.6 }, collar: 1, collarC: 0xf0e6d0, sleeves: 'long', cuffs: 1, boots: 'mid', bootCuff: 'acc',
    weapon: { t: 'sword', len: 0.6, wid: 0.08 }, off: { t: 'dagger', len: 0.3 } },
  // Cloud of Darkness: pale, a wild silver mane, crimson and black body wrap, a black-red cape, yellow serpent tendrils
  6: { s: 1.19, w: 0.85, fem: 1, pal: { skin: 0xe8d4cc, hair: 0xd8dce6, main: 0xa82434, sub: 0x1c1418, acc: 0xe8c040, cape: 0x3a1018, boot: 0xe8d4cc, eye: 0x8a2030 },
    c2: { main: 0xe8e8f0, sub: 0x2a2a3a, cape: 0x2a2a4a, acc: 0xe8c040 }, c3: { main: 0xf0f0f8, sub: 0xb8c8e0, cape: 0xd0d8e8, acc: 0xa0b8e0, hair: 0xf0f0f8 },
    hair: 'mane', ho: { len: 0.55, n: 7 }, chest: 'skin', bust: 'main', waist: 'skin', bare: 0, sleeves: 'bare', legs: 'bare', boots: 0, pelvis: 'main', belt: 'main', glove: 'long', glove2: 1,
    cape: { len: 1.05, w: 0.5, w2: 1.0, rag: 1, half: 0xf0f0f4 }, tendrils: 6, weapon: { t: 'none' }, off: { t: 'none' } },
  // Cecil (Dark Knight form, as on the disc's default): black-violet spiked plate, a horned closed helm, a dark curved blade
  7: { s: 1.068, w: 1.06, pal: { metal: 0x2e2a40, main: 0x2a2638, sub: 0x1e1c2a, acc: 0x6a5aa0, hornc: 0x3a3450, blade: 0x6a6a8a, boot: 0x2a2638, glove: 0x2a2638, eye: 0x8a7ad0, gold: 0xb8a060 },
    c2: { metal: 0x5a2a2a, main: 0x4a2424, sub: 0x2a1616, hornc: 0x6a3030, acc: 0xb85a4a }, c3: { metal: 0x18181c, main: 0x141418, sub: 0x0e0e12, hornc: 0x242428, acc: 0x5a5a64 },
    helm: 'helm', ho: { horn: 0.26, spread: 1.6, up: 0.9, fins: 3, wc: 'metal' }, plate: 1, pads: 'spiked', padS: 1.1, sleeves: 'metal', legs: 'armor', boots: 'tall', glove: 1, gem: 'gold',
    weapon: { t: 'katana', len: 1.25, curve: 0.04, blade: 0x6a6a8a, guard: 0x3a3450 } },
  // Golbez: a giant in black plate with gold seams, gold-horned helm, a vast blue cape; fights bare-handed with magic
  8: { s: 1.472, w: 1.45, bulk: 1.15, o: { shoulder: 1.2 }, pal: { metal: 0x23253a, main: 0x1e2034, sub: 0x161828, acc: 0xc8a040, gold: 0xd8b048, cape: 0x24307a, boot: 0x1a1c2c, glove: 0x23253a },
    c2: { cape: 0x8a1c1c, acc: 0xd8b048, metal: 0x1a1a1a, main: 0x141414 }, c3: { metal: 0x5a4a3a, main: 0x6a5a48, sub: 0x3a2e24, cape: 0x3a3028, acc: 0xa08060 },
    helm: 'golbez', ho: { hornc: 'gold' }, plate: 1, plateTrim: 'gold', pads: 'tall', padS: 1.3, padC: 'metal', spikeC: 'gold', sleeves: 'metal', legs: 'armor', boots: 'tall', glove: 1, gem: 'gold',
    cape: { len: 1.35, w: 0.6, w2: 1.4, lining: 0x1a1c3a }, coat: { len: 0.75, c: 'sub', trim: 'gold' }, weapon: { t: 'none' }, off: { t: 'none' }, glow: 0x8aa8ff },
  // Bartz: brown shaggy hair, pale blue tunic, a short red cape, white trousers with silver greaves, blue boots
  9: { s: 0.98, w: 0.98, pal: { skin: 0xf0cfb4, hair: 0x6a4a30, main: 0xb8d0e8, sub: 0xeae6e0, acc: 0x5a4a3a, metal: 0xc8ccd4, cape: 0xb83030, boot: 0x3a5aa0, blade: 0xe0e8f4, glove: 0x6a5040 },
    c2: { main: 0xe08a3a, sub: 0xf0e8e0, cape: 0x8a3a2a, hair: 0xd8d8e0 }, c3: { main: 0x2a52b0, sub: 0xe0d8c8, cape: 0xc02828, boot: 0x2a7a3a, hair: 0x7a4a2a },
    hair: 'shaggy', ho: { bang: 0.11 }, pads: 'one', padC: 'metal', vest: 0x4a6aa0, sleeves: 'short', legs: 'armor', greaveC: 'metal', boots: 'mid', glove: 1, cape: { len: 0.7, w: 0.36, w2: 0.55 },
    weapon: { t: 'sword', len: 0.9, wid: 0.1 }, off: { t: 'dagger', len: 0.32 } },
  // Exdeath: a huge pale-blue armoured form with gold ornament, horned great helm, a long blue-white robe skirt, a gold sword
  10: { s: 1.55, w: 1.45, bulk: 1.15, o: { shoulder: 1.15 }, pal: { metal: 0x9ab4dc, main: 0x8aa8d8, sub: 0x3a4a8a, acc: 0xd8b040, gold: 0xe0b848, hornc: 0x5a3a8a, hc: 0x9ab4dc, blade: 0xe8c860, boot: 0x8aa8d8, glove: 0x8aa8d8, cape: 0x3a4a8a },
    c2: { metal: 0xa8d0a8, main: 0x98c098, sub: 0x5a7a5a, hc: 0xa8d0a8, cape: 0x6a4a8a }, c3: { metal: 0x24242a, main: 0x1e1e24, sub: 0x2a3aa0, hc: 0x24242a, acc: 0xe0c050, cape: 0x2a3aa0 },
    helm: 'exdeath', plate: 1, plateTrim: 'gold', pads: 'tall', padS: 1.4, padC: 'metal', spikeC: 'gold', sleeves: 'metal', legs: 'armor', glove: 1, gem: 'gold',
    skirt: { len: 0.85, r0: 0.2, r1: 0.38, c: 0xe8eef8, c2: 0x3a4a8a, trim: 'gold' }, cape: { len: 1.1, w: 0.5, w2: 0.9 }, weapon: { t: 'katana', len: 1.0, curve: 0.08, blade: 0xe8c860, guard: 0xd8b040 } },
  // Terra: blonde high ponytail, a red strapless top, pale floral leggings, a pink sash; a slim sword (and magic)
  11: { s: 0.92, w: 0.86, fem: 1, pal: { skin: 0xf4d8c8, hair: 0xf0d890, main: 0xd8344a, sub: 0xf0dcd4, acc: 0xe8a0c0, boot: 0xd8344a, blade: 0xe8eef8, glove: 0xd8344a },
    c2: { hair: 0x6ad0a0, main: 0xd02a3a, sub: 0xe8c8c0, acc: 0xf0b0c8 }, c3: { hair: 0xf0e0b0, main: 0xf0f4f8, sub: 0xc8d8ec, acc: 0x8ab0e0, boot: 0xe0e8f0 },
    hair: 'pony', ho: { high: 1, len: 0.5, tie: 'acc', locks: 0.2 }, bare: 'v', sleeves: 'bare', glove: 'long', legs: 'tights', legC: 'sub', shinC: 'sub', boots: 'mid', sash: { c: 'acc', len: 0.5 },
    skirt: { len: 0.22, r0: 0.16, r1: 0.22, c: 'main' }, weapon: { t: 'sword', len: 0.75, wid: 0.07, guard: 0xe8a0c0 }, glow: 0xff8ab0 },
  // Kefka: white-painted jester; blond hair tied high with feathers, a red long coat, yellow sleeves, striped legs, magic
  12: { s: 1.12, w: 0.9, pal: { skin: 0xf6f2ee, face: 0xf8f6f4, hair: 0xf0d860, main: 0xd8b030, sub: 0x3a5ab0, acc: 0xc83040, gold: 0xf0d030, cape: 0xc02a3a, boot: 0xc8b8a0, glove: 0xd8c0b0, eye: 0x7a1830 },
    c2: { main: 0xf0e8f0, cape: 0xe880b0, acc: 0xd04080, sub: 0x8a8aa8 }, c3: { main: 0x8ac040, cape: 0xe8d040, acc: 0x3a9a3a, sub: 0xd8d040 },
    helm: 'jester', face: 'face', paint: 0xd04070, coat: { len: 0.95, c: 'cape', trim: 'gold' }, vest: 0xc83040, sleeves: 'long', sleeveC: 'main', wideSleeves: 0.6, wideC: 'acc', legs: 'pants', legC: 'sub', boots: 'mid', collar: 1, collarC: 'gold',
    cape: { len: 0.6, w: 0.35, w2: 0.5, rag: 1 }, weapon: { t: 'none' }, off: { t: 'none' }, glow: 0xff70d0 },
  // Cloud: tall gold spikes, a sleeveless navy top, one big left pauldron, baggy navy trousers, brown boots, the oversized buster sword
  13: { s: 0.96, w: 1.0, pal: { skin: 0xf0cfb4, hair: 0xf0d860, main: 0x2c3654, sub: 0x2a3050, acc: 0x6a4a30, metal: 0xb4bac8, blade: 0xb8c0cc, boot: 0x5a3a24, glove: 0x4a3426, grip: 0x3a2a22, eye: 0x6ab8e8 },
    c2: { main: 0x141418, sub: 0x18181c, acc: 0x2a2a30, boot: 0x1a1a1e, glove: 0x1a1a1e }, c3: { main: 0x24305a, sub: 0x1e2440, acc: 0x8a2a2a },
    idle: { R: [-0.24, -0.22, 0.26, 0.05, 1, 0.25] }, hair: 'spiky', ho: { n: 8, len: 0.22, up: 0.55 }, eyeC: 'eye', sleeves: 'bare', glove: 1, pads: 'one', padS: 1.25, padC: 'metal', baggy: 1, boots: 'mid', belt: 0x6a4a30, buckle: 0xb4bac8, collar: 1, collarC: 'main',
    weapon: { t: 'big', len: 1.25, wid: 0.27, tip: 'slant', holes: 1, blade: 0xb8c0cc, spine: 0x8a92a0, guard: 0x5a5e68 } },
  // Sephiroth: very long silver hair, a long black coat with silver pauldrons, green eyes, the very long katana
  14: { s: 1.1, w: 0.95, pal: { skin: 0xf0dcd0, hair: 0xdcdee8, main: 0x141418, sub: 0x1a1a1e, acc: 0x9aa0b0, metal: 0xb0b6c4, blade: 0xdfe4ee, boot: 0x101014, glove: 0x18181c, eye: 0x4ae07a },
    c2: { main: 0xe8cfc0, sub: 0x141418, acc: 0x2a2a30 }, c3: { main: 0x22222a, sub: 0x18181e, acc: 0x7a7a88, metal: 0x8a8a98 },
    lefty: 1, idle: { R: [-0.27, -0.33, 0.12, -0.15, -0.7, 0.7] }, hair: 'long', ho: { len: 1.0, tip: 0.22, wid: 0.3, locks: 0.3, bn: 3 }, eyeC: 'eye', bare: 'v', pads: 'round', padC: 'metal', sleeves: 'long', glove: 1, boots: 'tall', belt: 0x2a2a30,
    coat: { len: 1.0, c: 'main', flare: 0.5 }, weapon: { t: 'katana', len: 1.95, curve: 0.03, blade: 0xdfe4ee, guard: 0x8a8e98 } },
  // Squall: brown shaggy hair, black leather jacket with a white fur collar, white shirt, black trousers with belts, the blue-bladed gunblade
  15: { s: 1.049, w: 1.0, pal: { skin: 0xf0cfb4, hair: 0x4a3426, main: 0x18181c, sub: 0x1c1c22, acc: 0x8a8e98, metal: 0xa8aebc, blade: 0x3a7cf0, boot: 0x16161a, glove: 0x18181c },
    c2: { main: 0x1a1e2c, sub: 0x1a1e2c, acc: 0xd8b048 }, c3: { main: 0x2a2420, sub: 0x2a2420, acc: 0x6a5a4a },
    idle: { R: [-0.2, 0.0, 0.16, -0.15, 0.75, -0.55] }, hair: 'shaggy', ho: { bang: 0.12, len: 0.16 }, collar: 'fur', bare: 'v', chest: 'main', sleeves: 'long', glove: 1, boots: 'mid', belt: 0x2a2a30, buckle: 0xa8aebc, sash: { c: 0x2a2a30, len: 0.3 },
    coat: { len: 0.32, c: 'main', front: false }, weapon: { t: 'gunblade', len: 0.95, blade: 0x3a7cf0, back: 0x24242a, drum: 0x9aa0ac, chain: 1 } },
  // Ultimecia: crimson gown, black feathered shoulders and small wings, pale skin, silver hair swept into a horned headdress, magic
  16: { s: 0.898, w: 0.88, fem: 1, pal: { skin: 0xf0e0e4, hair: 0xe6e2ea, main: 0xa81c2c, sub: 0x8a1424, acc: 0x1a1418, hornc: 0x8a8090, hc: 0x5a1a3a, wing: 0x181418, cape: 0x1c161a, boot: 0x1a1418, glove: 0x6a3a8a },
    c2: { main: 0xe0ccaa, sub: 0xc8b088, hair: 0xe8d8b0, wing: 0x8a7a5a, cape: 0xa89068 }, c3: { main: 0x16141a, sub: 0x141218, hair: 0x2a1a1e, wing: 0x0e0e10, hc: 0x3a2a3a },
    helm: 'sorceress', ho: { len: 0.75 }, bust: 'skin', bare: 'v', pads: 'round', padC: 'wing', padS: 1.3, sleeves: 'bare', glove: 'long', legs: 'bare',
    skirt: { len: 0.95, r0: 0.17, r1: 0.42, c: 'main', c2: 'sub' }, coat: { len: 0.85, c: 'wing', flare: 0.6, sides: 1 }, cape: { len: 0.95, w: 0.4, w2: 0.7, rag: 1 }, weapon: { t: 'none' }, off: { t: 'none' }, glow: 0xff5a8a },
  // Zidane: blond hair in a low tail, teal vest over a frilled shirt, blue trousers, a monkey tail, two curved thief blades
  17: { s: 0.795, w: 0.9, pal: { skin: 0xf0cfb4, hair: 0xf0d470, main: 0x2a7a90, sub: 0x2a4a8a, acc: 0xe8e0d0, metal: 0xc8ccd4, blade: 0xe0a8b8, boot: 0xd8d8e0, glove: 0x6a8aa0, cape: 0xf0e8d8 },
    c2: { main: 0x2a3060, sub: 0x1e2244, acc: 0xc8c8d8 }, c3: { main: 0xa8885a, sub: 0x7a6040, acc: 0xe8dcc0, hair: 0xe8c860 },
    hair: 'pony', ho: { len: 0.32, locks: 0.18, tie: 'acc' }, vest: 0x2a7a90, chest: 'acc', collar: 1, collarC: 'acc', sleeves: 'long', sleeveC: 'acc', glove: 1, legs: 'pants', boots: 'mid', bootCuff: 0xe8e8f0,
    tail: { len: 0.75, w: 0.07, c: 0xe8c060, tip: 0xf0d470 }, weapon: { t: 'dagger', len: 0.5, curve: 0.08, blade: 0xe0a8b8 }, off: { t: 'dagger', len: 0.5, curve: 0.08, blade: 0xe0a8b8 } },
  // Kuja: a silver mane, a dark bodice with gold, a white-lavender flared half-skirt, bare midriff, magic
  18: { s: 1.039, w: 0.82, pal: { skin: 0xf0dcd4, hair: 0xd8dae6, main: 0x2a2234, sub: 0x1e1828, acc: 0xd8b048, gold: 0xe0c050, cape: 0xe8e0f0, boot: 0x2a2234, glove: 0xe8e0f0, wing: 0xe8d8ff },
    c2: { main: 0xe8e4f0, sub: 0xb8b0d0, cape: 0xd8d0f0, acc: 0x8a7ab0 }, c3: { main: 0x3a3a44, sub: 0x2a2a32, cape: 0xf0f0f4, hair: 0xf0f0f4 },
    hair: 'mane', ho: { len: 0.45, n: 6 }, waist: 'skin', bare: 0, pads: 'round', padC: 'acc', sleeves: 'long', sleeveC: 'cape', wideSleeves: 0.8, wideC: 'cape', legs: 'pants', boots: 'tall',
    skirt: { len: 0.62, r0: 0.17, r1: 0.42, c: 'cape', c2: 0xb8a8d8, z: 0.7 }, weapon: { t: 'none' }, off: { t: 'none' }, glow: 0xc890ff },
  // Tidus: light brown spikes, a yellow-black open hooded vest, one long and one short trouser leg, the blue curved blade
  19: { s: 0.96, w: 0.96, pal: { skin: 0xf0cfb4, hair: 0xd8b070, main: 0xe0c030, sub: 0x1c1c22, acc: 0x3a6ad0, metal: 0xb0b8c8, blade: 0x3a8cf0, boot: 0x2a3a70, glove: 0x1c1c22, eye: 0x4a8ad8 },
    c2: { main: 0x2a5ad0, sub: 0x24242e, acc: 0xe0c030 }, c3: { main: 0xf0cfb4, sub: 0x2a2a34, acc: 0x3a6ad0 },
    hair: 'spiky', ho: { n: 7, len: 0.15, up: 0.3 }, vest: 0x1c1c22, chest: 'main', collar: 1, collarC: 0xf0f0f4, bare: 'v', sleeves: 'short', sleeveC: 'sub', glove: 1, legs: 'pants', o: { shortLeg: 'L' }, boots: 'mid',
    weapon: { t: 'blitz', len: 1.0, blade: 0x3a8cf0, blade2: 0x6ab0ff, edge: 0xd8e8ff, guard: 0xe0c030 } },
  // Jecht: big, bare-chested and tanned with black hair and a red headband, orange-flame loincloth over black trousers, the giant black-red sword
  20: { s: 1.086, w: 1.35, bulk: 1.12, pal: { skin: 0xc89070, hair: 0x1e1814, main: 0xc89070, sub: 0x1e1e24, acc: 0xc83020, metal: 0x5a5a64, blade: 0x24242a, spine: 0xc83020, boot: 0x2a2018, glove: 0x2a2a30 },
    c2: { sub: 0xd86a20, acc: 0x1e1e24 }, c3: { sub: 0x2a4a8a, acc: 0xd8d8e0 },
    helm: 'band', ho: { hair: 'wild', bandC: 'acc', tails: 0.3, len: 0.25 }, chest: 'skin', waist: 'skin', sleeves: 'bare', pads: 'one', padC: 'metal', bracers: 0x2a2a30, legs: 'pants', boots: 0, legs2: 1,
    loin: { len: 0.55, c: 0xe07820, back: 0.6, c2: 0xc83020 }, belt: 0x6a4a30, weapon: { t: 'big', len: 1.45, wid: 0.32, tip: 'jag', blade: 0x24242a, spine: 0xc83020, guard: 0x3a3a40 } },
  // Shantotto: a tiny round-headed caster; brown-blonde twin buns, a dark robe with gold trim, a short rod
  21: { s: 0.529, w: 1.3, headS: 1.55, o: { leg: 0.7, torso: 0.78, arm: 0.72 }, fem: 1, pal: { skin: 0xf4dcc8, hair: 0xc8a060, main: 0x3a2a30, sub: 0x2a2026, acc: 0xd8b050, boot: 0x4a3028, glove: 0x3a2a30, gold: 0xd8b050, cape: 0x3a2a30 },
    c2: { main: 0x2a2a6a, sub: 0x1e1e4a, acc: 0xe0c060 }, c3: { main: 0x5a2a20, sub: 0x3a1e18 },
    hair: 'twin', ho: { len: 0.1 }, ears: 0.09, sleeves: 'long', wideSleeves: 1.0, wideC: 'acc', skirt: { len: 0.32, r0: 0.17, r1: 0.25, c: 'main', trim: 'acc' }, boots: 'mid',
    weapon: { t: 'rod', len: 0.65, orb: 0.06, wings: 1, cap: 'gold' }, glow: 0xffa040 },
  // Gabranth: black Judge plate with silver seams, a dark cape, the bare-headed default (blond), two hooked blades
  22: { s: 1.05, w: 1.15, pal: { skin: 0xecc8a8, hair: 0xd0b070, metal: 0x2a2a30, main: 0x24242a, sub: 0x1a1a1e, acc: 0xb8bcc8, cape: 0x18181c, boot: 0x1a1a1e, blade: 0x3a3a40, glove: 0x2a2a30, gold: 0xb8a060 },
    c2: { metal: 0x3a3a3e, hair: 0xd8c080, acc: 0xd8b048 }, c3: { metal: 0xb8bcc8, main: 0xa8acb8, sub: 0x6a6e78, cape: 0x3a4a7a, hair: 0xe0c880 },
    hair: 'short', plate: 1, plateTrim: 'acc', pads: 'spiked', padS: 1.15, sleeves: 'metal', legs: 'armor', greaveC: 'metal', boots: 'tall', glove: 1, cape: { len: 1.15, w: 0.5, w2: 0.95 }, tabard: 0x1a1a1e,
    weapon: { t: 'saber', len: 1.05, blade: 0x3a3a40, edge: 0xd8b048 }, off: { t: 'saber', len: 0.95, blade: 0x3a3a40, edge: 0xd8b048 } },
  // Kain: violet dragoon plate with a gold chest jewel, the finned dragoon helm with a long blond tail, a long lance
  24: { s: 1.122, w: 1.05, pal: { skin: 0xf0cfb4, hair: 0xf0dca0, metal: 0x5a3a8a, main: 0x4a2e78, sub: 0x2e1e4e, acc: 0xd8b048, hc: 0x5a3a8a, wc: 0x7a5aaa, boot: 0x3a2860, blade: 0xd8dce8, grip: 0x2a1e3a, glove: 0x4a2e78, gold: 0xe0c050 },
    c2: { metal: 0x2a3a7a, main: 0x24306a, sub: 0x1a2048, hc: 0x2a3a7a, wc: 0x4a5a9a, glove: 0x24306a }, c3: { metal: 0xe8e8f0, main: 0xd8d8e4, sub: 0x3a5aa0, hc: 0xe8e8f0, wc: 0x7a9ad0, glove: 0xd8d8e4 },
    helm: 'dragoon', hair: 'pony', hairUnder: 1, ho: { len: 0.55 }, plate: 1, gem: 'gold', pads: 'spiked', padS: 1.1, sleeves: 'metal', legs: 'armor', boots: 'tall', glove: 1,
    weapon: { t: 'spear', len: 2.3, blade: 0xd8dce8, shaft: 0x2a1e3a } },
  // Gilgamesh: big; crimson kabuto helm with a skull mouthpiece, red-violet armour and puffed patterned trousers, a red cape, swords on his back
  25: { s: 1.266, w: 1.45, bulk: 1.12, pal: { skin: 0xd8b8a0, hair: 0xf0f0f0, metal: 0xd8b048, main: 0xb02a2a, sub: 0x8a4a6a, acc: 0xd8b048, hc: 0xb02a2a, gold: 0xe0c050, cape: 0xa02020, boot: 0x6a2a1a, blade: 0xe4e8f2, glove: 0xf0f0f0 },
    c2: { main: 0xc83020, cape: 0xc02818, sub: 0xa84a60, hc: 0xc83020 }, c3: { main: 0x24242a, hc: 0x24242a, metal: 0xd8b048, sub: 0x2a6a3a, cape: 0x1e5a2a },
    helm: 'kabuto', ho: { mouth: 0xe8e0d0 }, plate: 1, plateC: 'main', plateTrim: 'gold', pads: 'tall', padS: 1.3, padC: 'gold', spikeC: 'main', sleeves: 'metal', glove: 1, baggy: 1, legC: 'sub', boots: 'tall',
    cape: { len: 1.1, w: 0.55, w2: 1.0 }, backSwords: [0xe4e8f2, 0xd8b048, 0x7ad070, 0xc83030], weapon: { t: 'big', len: 1.2, wid: 0.2, blade: 0xe4e8f2, guard: 0xd8b048 } },
  // Tifa: very long black hair, white tank top, black mini skirt with suspenders, bare midriff, red-black gloves, red boots
  26: { s: 0.93, w: 0.84, fem: 1, pal: { skin: 0xf4d8c8, hair: 0x1c1418, main: 0xf4f2ee, sub: 0x1c1c20, acc: 0x8a2a2a, boot: 0xb02828, glove: 0x1c1c20, blade: 0x8a2a2a, cuff: 0xc83030 },
    c2: { main: 0x1c1c20, sub: 0x141418, boot: 0x1a1a1e, acc: 0x4a4a52 }, c3: { main: 0xe8d8b8, sub: 0x7a4a2a, boot: 0x6a3a20, acc: 0xa04a2a },
    hair: 'long', ho: { len: 0.9, tip: 0.1, wid: 0.2, locks: 0.28, bn: 5 }, waist: 'skin', bare: 0, sleeves: 'bare', glove: 1, legs: 'bare', boots: 'mid', bootCuff: 0x1c1c20, belt: 0x1c1c20,
    vest: 0x1c1c20, skirt: { len: 0.24, r0: 0.16, r1: 0.22, c: 'sub' }, weapon: { t: 'fist', blade: 0x1c1c20, cuff: 0xc83030 }, off: { t: 'fist', blade: 0x1c1c20, cuff: 0xc83030 } },
  // Laguna: long black hair, a blue soldier's jacket with armour pieces, loose brown trousers, a heavy red-orange machine gun
  27: { s: 1.04, w: 1.02, pal: { skin: 0xf0cfb4, hair: 0x1c1a20, main: 0x2a3a6a, sub: 0x5a3a2a, acc: 0x8a6a4a, metal: 0x6a7080, boot: 0x1c1c22, glove: 0x2a2a30, body: 0xc8401c, stock: 0xd86a20 },
    c2: { main: 0x2a4a9a, sub: 0x3a4a6a }, c3: { main: 0x7ab0d8, sub: 0x4a5a3a, acc: 0xe0d8c8 },
    hair: 'long', ho: { len: 0.45, tip: 0.14, wid: 0.22, bn: 5 }, pads: 'round', padC: 'metal', bracers: 'metal', sleeves: 'long', glove: 1, baggy: 1, boots: 'mid', belt: 0x3a2a20,
    weapon: { t: 'rifle', body: 0xc8401c, stock: 0xd86a20 } },
  // Yuna: brown bob with a long back tail, a white top with detached flowing sleeves, a long dark-violet skirt, the gold-ringed staff
  28: { s: 0.9, w: 0.84, fem: 1, pal: { skin: 0xf4dcc8, hair: 0x6a4a34, main: 0xf4f2f0, sub: 0x3a2a5a, acc: 0xe8a0c8, gold: 0xe0c050, boot: 0x2a2a3a, blade: 0x3a5ab0, grip: 0x3a5ab0, eye: 0x4a6ad0 },
    c2: { main: 0xe8e0f4, sub: 0xb8a8d8, acc: 0xd0a0e0 }, c3: { main: 0xf8f8fa, sub: 0xf0f0f4, acc: 0xe0e4f0, hair: 0x7a5a40 },
    hair: 'bob', ho: { tail: 0.5, side: 0.18 }, bare: 'v', sleeves: 'bare', wideSleeves: 1.4, wideC: 'main', sash: { c: 0xe0c050, len: 0.4 },
    skirt: { len: 0.82, r0: 0.16, r1: 0.3, c: 'sub', trim: 'acc' }, weapon: { t: 'staff', len: 1.45, head: 'ring', shaft: 0x3a5ab0, ring: 0xe0c050 }, glow: 0x8ad0ff },
  // Prishe: lavender-silver bob with pointed ears, a dark navy outfit with red trim, brown boots, iron-clad fists
  29: { s: 0.83, w: 0.9, fem: 1, pal: { skin: 0xd8a888, hair: 0xd8d0e8, main: 0x2a2e48, sub: 0x3a3a50, acc: 0xc83030, metal: 0xa8b0c0, boot: 0x7a5434, glove: 0x6a5040, blade: 0x8a90a0, cuff: 0xc83030 },
    c2: { main: 0x1e1e24, sub: 0x2a2a30 }, c3: { main: 0x6a4a30, sub: 0x5a3e28, acc: 0xd8b048 },
    hair: 'bob', ho: { side: 0.12 }, ears: 0.12, sleeves: 'short', glove: 1, bracers: 'metal', legs: 'shorts', boots: 'mid', bootCuff: 0xd8c8a0, skirt: { len: 0.2, r0: 0.16, r1: 0.22, c: 'sub', trim: 'acc' },
    weapon: { t: 'fist', blade: 0x8a90a0, cuff: 0xc83030, spikes: 1 }, off: { t: 'fist', blade: 0x8a90a0, cuff: 0xc83030, spikes: 1 } },
  // Vaan: ash-blond spikes, an open red-brown vest on a bare chest, baggy trousers with a knee plate, a sword and a round shield
  30: { s: 0.96, w: 0.94, pal: { skin: 0xe8c0a0, hair: 0xd8c89a, main: 0xe8c0a0, sub: 0x6a5440, acc: 0xa83a2a, metal: 0x8a8a90, boot: 0x4a3a2a, blade: 0xd8dce4, glove: 0x5a4430, cape: 0x8a3a2a },
    c2: { sub: 0x4a4a58, acc: 0x3a5a8a }, c3: { sub: 0x8a6a4a, acc: 0x2a6a8a },
    hair: 'spiky', ho: { n: 7, len: 0.14, up: 0.2 }, chest: 'skin', vest: 0xa83a2a, waist: 'skin', sleeves: 'bare', glove: 1, bracers: 0x5a4430, baggy: 1, boots: 'mid', belt: 0x6a4a30,
    shield: { c: 0x8a6a4a, c2: 0x6a6a70, rim: 0x5a5a60, r: 0.2, tall: 1, seg: 9 }, weapon: { t: 'sword', len: 0.85, wid: 0.11 } },
  // Lightning: pink side-swept hair, a beige-and-white vest, a red half cape on the left, a short dark skirt, tall boots, the gunblade saber
  31: { s: 0.95, w: 0.86, fem: 1, pal: { skin: 0xf4dcc8, hair: 0xf0a8b8, main: 0xd8ccb0, sub: 0x3a3a40, acc: 0x8a6a4a, metal: 0xb8bcc8, cape: 0xb82830, boot: 0x5a4430, blade: 0xe0e6f0, glove: 0x3a3a40 },
    c2: { hair: 0xe6e6ee, main: 0xf0f0f4, sub: 0x9aa0b0, cape: 0x7a8aa8 }, c3: { hair: 0x6a4a3a, main: 0x3a3028, sub: 0x2a2420, cape: 0x4a3a2a },
    hair: 'side', ho: { len: 0.34 }, collar: 1, collarC: 0xf0f0f0, pads: 'one', padC: 'metal', sleeves: 'bare', glove: 'long', legs: 'bare', boots: 'tall', belt: 0x5a4430,
    skirt: { len: 0.2, r0: 0.16, r1: 0.22, c: 'sub' }, cape: { len: 0.85, w: 0.2, w2: 0.32 }, extra: null, weapon: { t: 'saber', len: 0.85, blade: 0xe0e6f0, edge: 0xb8bcc8 } },
  // Feral Chaos: a hulking horned beast; ember-veined dark hide, gold leg plates, ragged dark wings, claws
  32: { s: 1.55, w: 1.45, bulk: 1.25, o: { shoulder: 1.25 }, pal: { skin: 0x3a2622, hair: 0x2a1814, main: 0x3a2622, sub: 0x2a1a16, acc: 0xe85a1a, hornc: 0xd8a030, wing: 0x241614, eye: 0xffc040, boot: 0xd8a030, metal: 0xd8a030 },
    c2: { skin: 0x1e3a2a, main: 0x1e3a2a, sub: 0x162a1e, acc: 0x8ae040, wing: 0x142a1e, hornc: 0xb8d040 }, c3: { skin: 0x5a1e14, main: 0x5a1e14, acc: 0xffb030, wing: 0x3a1410 },
    helm: 'beast', bodySkin: 'skin', chest: 'skin', waist: 'skin', pelvis: 'sub', sleeves: 'bare', legs: 'armor', greaveC: 'metal', pads: 'spiked', padC: 'hornc', padS: 1.3,
    wings: { n: 5, len: 1.4, fat: 1.4, c2: 0x5a1e14 }, tail: { len: 0.9, w: 0.1, c: 'skin', tip: 0xd8a030 }, weapon: { t: 'claw', claw: 'hornc' }, off: { t: 'claw', claw: 'hornc' }, trail: 0xff7a2a },
  // Aerith (assist-only on the retail disc: no player model to compare with): long brown braid with a pink ribbon, a pink dress, a short red jacket, brown boots, a staff
  33: { s: 0.91, w: 0.84, fem: 1, pal: { skin: 0xf4dcc8, hair: 0x7a5034, main: 0xe890b0, sub: 0xe080a4, acc: 0xf0a0c0, cape: 0xb02a30, boot: 0x6a4a30, grip: 0x8a8e98, gold: 0xc8ccd4, eye: 0x4ab870, glove: 0xe890b0 },
    c2: { main: 0x6a8ad8, sub: 0x5a78c8, cape: 0xf0f0f4, acc: 0xf0a0c0 }, c3: { main: 0xf4f2f0, sub: 0xe8e4e0, cape: 0x3a6a4a, acc: 0xe86a90 },
    hair: 'braid', ho: { ribbon: 0xf080a8 }, eyeC: 'eye', vest: 0xb02a30, sleeves: 'short', sleeveC: 'cape', boots: 'mid', legs: 'bare', belt: 0x6a4a30,
    skirt: { len: 0.82, r0: 0.16, r1: 0.3, c: 'main', c2: 'sub' }, weapon: { t: 'staff', len: 1.5, shaft: 0x8a8e98, prong: 0xc8ccd4 }, glow: 0x9affc0 },
};
export const GENERIC = { s: 1, w: 1, pal: { main: 0x6a707c, sub: 0x474c58, acc: 0xb8bcc8, hair: 0x555a66 }, hair: 'short', weapon: { t: 'sword' } };

/** the real models' body height (m; bind-idle bbox of the body part, weapons left out), per fighter: what the stand-ins' `s` was matched to, and what the podium sizes both kinds by */
export const ISO_BODY_H = {"1":2.435,"2":3.005,"3":2.312,"4":2.253,"5":1.598,"6":2.18,"7":2.045,"8":3.374,"9":1.787,"10":3.229,"11":1.649,"12":2.347,"13":1.836,"14":2.02,"15":1.915,"16":1.932,"17":1.452,"18":1.904,"19":1.775,"20":1.983,"21":0.84,"22":1.952,"24":2.147,"25":2.61,"26":1.689,"28":1.626,"29":1.519,"30":1.798,"31":1.725,"32":6.23};
