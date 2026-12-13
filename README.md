# Dynamic Clipping Fix

**Version 1.0.1 (release)** · SKSE plugin for Skyrim Special Edition / Anniversary Edition · by RayzarSkyrim

Dynamic Clipping Fix reduces clipping between bodies and the armor and clothing worn over them, at runtime, for whatever body shape the character currently has. It works with body morphs (OBody, RaceMenu sliders and other morph mods) and recomputes when the body changes.

It does two things:

- **Hide body** (culling): body triangles that are covered by a piece of armor are hidden, so the skin can't poke through. A margin of visible body is kept along the piece's edges so no holes show.
- **Push out** (inflation): armor that dips into or touches the body is pushed outward a little, with a smooth falloff, so it sits on top of the skin.

Nothing is changed on disk. Each affected shape gets its own in-memory copy of its mesh data, so other actors wearing the same mesh are not affected.

---

## Contents

- [Requirements](#requirements)
- [Installation](#installation)
- [How it works](#how-it-works)
- [The menu](#the-menu)
  - [Settings page](#settings-page)
  - [Equipped armor page](#equipped-armor-page)
  - [Keep-visible mask painter](#keep-visible-mask-painter)
- [Translations](#translations)
- [Where settings are stored](#where-settings-are-stored)
- [INI reference](#ini-reference)
- [Shared settings file format](#shared-settings-file-format)
- [Compatibility](#compatibility)
- [Troubleshooting](#troubleshooting)
- [Credits](#credits)
- [License](#license)

---

## Requirements

| | |
|---|---|
| **Skyrim SE / AE** | Any version supported by Address Library |
| **[SKSE64](https://www.nexusmods.com/skyrimspecialedition/mods/30379)** | Required |
| **[Address Library for SKSE Plugins](https://www.nexusmods.com/skyrimspecialedition/mods/32444)** | Required |
| **[SKSE Menu Framework](https://www.nexusmods.com/skyrimspecialedition/mods/120352)** | Strongly recommended – all in-game settings, the Equipped armor page and the mask painter use it. Without it the plugin still runs, using `DynamicClippingFix.ini` only. |
| **[RaceMenu](https://www.nexusmods.com/skyrimspecialedition/mods/19080)** | Optional – needed to watch body morph changes (OBody and other morph mods go through RaceMenu's BodyMorph interface). Install the RaceMenu version that matches your game version (SE 1.5.97, AE 1.6.x, etc.). |

A body with a recognizable shape name is needed (3BA, CBBE, UBE, BHUNP and vanilla-named bodies are covered by default; see *Body shapes* below).

## Installation

Install with a mod manager (MO2 or Vortex). The archive contains:

```
SKSE/Plugins/DynamicClippingFix.dll
SKSE/Plugins/Translations/DynamicClippingFix/ja.json
SKSE/Plugins/Translations/DynamicClippingFix/Template/translation-template.json
```

The `Translations` folder is optional: without it the menus are in English. See [Translations](#translations).

`DynamicClippingFix.ini` and `DynamicClippingFix_Overrides.json` are created in `SKSE/Plugins` the first time settings are saved. With MO2 they end up in **Overwrite**. Move them into a mod of their own if you want to keep them tidy.

**Uninstalling:** remove the DLL. Nothing is written into the save's own data. The plugin's per-save settings live in the SKSE co-save and are simply ignored once the plugin is gone.

---

## How it works

1. When an actor equips something, loads in, or has its body rebuilt by another mod, the plugin reads the body and every equipped armor shape.
2. All comparisons are made in the **default (bind) pose** – the pose outfits are built in – with the actor's current body morphs included. A piece is only ever compared against the body directly under it, so animation doesn't change the result.
3. Each armor shape is handled according to its **mode**:
   - **Auto** – follows the global choice on the Settings page: *Hide the body under them* or *Push them out*. In hide mode, see-through shapes (alpha, or material opacity below 1.0) are pushed out instead, so the body stays visible under them.
   - **Hide body** – body triangles under this shape are hidden.
   - **Push out** – this shape is pushed out of the body.
   - **Off** – the shape is left alone.
4. The results are written into private copies of the affected meshes. Unchanged results are cached, so re-equipping or reloading is fast.
5. After body morph changes, the plugin waits until the updates stop (1 second by default), then recomputes – only if the morph values actually changed.
6. A few seconds after a save is loaded (5 by default, adjustable), every handled actor is fully redone once more, after body morphs and late equipment have settled.

**Shapes that are never touched**, whatever their mode, the name lists or the settings files say. They are not listed on the Equipped armor page, and the log names them on each slot's line:

- Shapes without a lighting shader – physics and collision proxies such as `VirtualBody`, `VirtualGround` or SMP `boxfull` shapes, and effect layers.
- Cum layers added by [Penetration Physics](https://www.nexusmods.com/skyrimspecialedition/mods/172002) (`PPA Fluid [...]`). They are copies of the mesh they cover; pushing them would lift the cum off the skin or the armor.
- RaceMenu overlays (`... [Ovl0]`, `... [SOvl0]`). RaceMenu normally attaches them outside the worn armor, sharing the body's skin data, so they follow the culling by themselves; this only guards against setups that put them inside an armor.

**Meshes split into partitions:** some outfits keep a separate copy of their vertices for each partition while all partitions draw from one buffer on the graphics card. These are pushed too: each vertex gets one push (from the partition that draws it, the largest if several do), written into every copy.

Jewelry slots (35 amulet, 36 ring, 42 circlet) are left alone in Auto mode by default. Hands and feet have their own, smaller push limits so glove fingers and toe caps don't balloon.

---

## The menu

Open **SKSE Menu Framework** and choose **Dynamic Clipping Fix**. There are two pages.

### Settings page

**General**

| Setting | What it does |
|---|---|
| Language | Language of this mod's menus (see [Translations](#translations)). Takes effect at once and is saved right away. The section names in SKSE Menu Framework's list change after restarting the game. |
| Hide the body under pieces (culling) | Master switch for hiding body triangles. |
| Push pieces out of the body | Master switch for pushing armor outward. |
| Outfit shapes in Auto mode | *Hide the body under them* or *Push them out*. Shapes given their own mode on the Equipped armor page keep it. |
| Who is affected | *Player only*, *Player + selected actors*, or *All nearby actors*. |
| Redo shapes other mods rebuild | Re-applies the fix after RaceMenu body morph updates, equipping, closing inventory-type menus and 3D updates. |
| Update after body morph changes / Delay | Recomputes once morph updates have stopped for the delay. |
| Refresh after loading a save | Seconds after a save loads before everyone handled is fully redone once (0 = off). |
| Include the player | Whether the player is handled. |
| Toggle key | DirectInput scan code (default 66 = F8). Aim at an actor and press it to add or remove them from *selected actors*. |

**Culling**

| Setting | What it does |
|---|---|
| Cover distance | How far a piece may sit from the body and still hide it. |
| Arms and legs cover distance | Stricter distance for arms and legs (bracers, pauldrons and boot tops often stand off the skin). |
| Edge margin | Body kept visible inside a piece's edges. |
| Extra margin per unit of gap | Keeps more body near edges where the piece stands away from the skin, so you can't look under the edge into a hole. |

**Inflation**

| Setting | What it does |
|---|---|
| Push style | *Follow the body* (tight fit) or *Even* (wide, gentle slopes, no spikes in tight areas). |
| Clearance | How far pushed pieces are kept above the body. |
| Search distance | Only pieces within this distance of the body are fixed. |
| Smoothing radius | Falloff of the push around fixed areas. |
| Maximum push | Largest push allowed. |
| Maximum depth | Body deeper inside a piece than this is left alone – real clipping is shallow; deeper overlap is usually intended. |
| See-through shapes are pushed out instead of hiding the body (Auto) | Lace, mesh and sheer shapes (alpha blending/testing, or material opacity below 1.0) are pushed out in Auto hide mode instead of hiding the body. A shape explicitly set to *Hide body* still hides it. |
| Only push away from body parts on the same bones | Stops arm pieces being pushed away from the chest, boot tops from the belly, etc. |
| Hands and feet | Separate clearance, maximum push and maximum depth for parts weighted to hand, finger, foot and toe bones. |

**Shape names** (comma separated, partial, not case-sensitive)

| Field | Default | Meaning |
|---|---|---|
| Body shapes | `3BA,BaseShape,CBBE,UBE,BHUNP,Body` | Names that identify the body. |
| Off in Auto mode | `cape,cloak,hair,virtual,collar` | Auto shapes left alone entirely. |
| Off in Auto mode: slots | `35,36,42` | Equipment slots left alone in Auto mode. Items that also use slot 32 are not excluded. |

**Save and apply** writes the INI and reprocesses everyone. **Reapply now** reprocesses without saving.

The bottom of the page lists selected actors and the latest result for each.

### Equipped armor page

Lists every armor piece the chosen actor is wearing, and every shape inside each piece.

- **Actor** – the player or any selected actor.
- **Changes apply to** – *This save* (SKSE co-save) or *All saves (shared file)*. See [Where settings are stored](#where-settings-are-stored).
- **Remove all glows** – unchecks every *Glow* and *Glow piece* box, for every actor, and removes the glows.
- **Reload shared file** – re-reads `DynamicClippingFix_Overrides.json` (handy after editing it by hand).

For each armor piece:

| Control | What it does |
|---|---|
| Fix this piece | Turns the fix on or off for the whole piece. When off, none of its shapes change and the body isn't hidden under it; the modes below are kept for when it's turned back on. |
| Whole piece | Mode for the whole piece. Changing it also changes shapes that had the piece's previous mode; shapes set differently keep their own. |
| Glow piece | Highlights the piece in game. Visual aid only – never saved, cleared when a save is loaded. |
| Save this piece to the shared file | Copies this piece's current settings (modes, toggles and masks) into the shared file and drops this save's own settings for it. |
| Paint / Edit keep-visible mask | Opens the [mask painter](#keep-visible-mask-painter). |
| Use shared settings | Drops this save's own settings for the piece. |

For each shape: an on/off toggle, a mode, a **Glow** checkbox, and its vertex count. The label in brackets shows where each value comes from: `default`, `shared`, `shared, from base armor` or `this save`.

### Keep-visible mask painter

Some outfits hide too much – for example a top with a gap under the chest, where the culling still hides part of the belly. The mask painter lets you paint body areas that a piece must **never** hide.

Open it with **Paint keep-visible mask** (or **Edit keep-visible mask**) on a piece. It opens in its own resizable window that stays above the menu, and stays open after the main menu is closed.

**What you see**

- The body in its default pose, with the actor's current body morphs.
- Painted areas in green. The area under the brush is highlighted (yellow when painting, red when erasing).
- **Display**: *Solid*, *Solid + wireframe* or *Wireframe*.
- **Show hidden (culled) body parts** – off: the body as it looks in game, hidden parts left out. On: the whole body, with hidden parts tinted pink so you can paint on them. This reflects the state when the body was read – use **Re-read body** after changes.
- **Show armor** – draws the piece being edited over the body, with an opacity slider. Display only: the brush paints the body underneath. Never saved; turned off when a save is loaded or another actor is picked.

**Controls**

| Input | Action |
|---|---|
| Left drag | Paint |
| Shift + left drag | Erase (or paint, when in Erase mode) |
| Right drag | Turn the view |
| Middle drag / Shift + right drag | Move the view |
| Mouse wheel | Zoom |
| Ctrl+Z | Undo |

- **Brush size** is in game units on the body's surface, not screen pixels. The brush only paints the side facing you.
- **Mirror** (on by default) also paints the matching spot on the other side of the body.
- **Front / Back / Left / Right** snap the view.
- **Undo**, **Clear all**, **Re-read body** (reloads the body after slider, morph or culling changes – painting is kept).
- **Save mask** stores the mask and reapplies the fix. **Cancel** or the window's close button discards the changes.

**Posing** (optional, to reach awkward areas)

- Tick **Pose** to show the body's bones. Only bones weighted to the body being masked are shown; other armor doesn't affect this.
- Click a joint, or pick it from the **Bone** list, to select it. Three rings appear – drag one to turn the bone around that axis; the bones below it follow.
- Click empty space in the view to deselect the bone.
- **Reset bone** resets the selected bone; **Reset Pose** resets all of them.
- Turning **Pose** off shows the default pose again without losing the pose.
- The pose is **not saved**. It's kept until *Reset Pose*, loading a save, starting a new game, or picking another actor. It only affects the painter view – culling and masks always work in the default pose.

**How masks are stored**

- Masks are stored **per armor piece, per body shape name and per body build**. A mask painted on a body named `3BA` is kept apart from one painted on `BaseShape`. Bodies that share a name but are different meshes – CBBE and BHUNP (both `BaseShape`), or UBE and UBE Necoco – each keep their own mask under that name.
- A body build is recognized by its vertex count, triangle count and a fingerprint of its mesh layout and bone list. Body morphs and the plugin's own culling don't change it. Only the mask made for the body actually worn is used; if there are masks only for other builds, the log says so and the Edit button shows how many.
- Masks from earlier test builds only know the vertex count. They're still used on a body with that vertex count, and are upgraded to the full identity the next time they're saved.
- Masks are saved like the other settings: to this save, or to the shared file, according to *Changes apply to*. **Save this piece to the shared file** copies them too.

**Idle camera:** the idle (auto-vanity) camera doesn't start spinning while the SKSE Menu Framework menu or the mask painter is open. The game's own setting and countdown are restored once both are closed.

---

## Translations

The menus can be shown in other languages. Translations are JSON files in:

```
Data/SKSE/Plugins/Translations/DynamicClippingFix/
```

- Every `*.json` file in that folder is a language. Nothing has to be registered: the folder is read again each time the **Language** list is opened, so a new or edited file shows up without restarting.
- The file name (without `.json`) is the language code saved in the INI (`Language = ja`). `en` is reserved for the built-in English.
- A Japanese translation (`ja.json`) is included.

**Making a translation**

1. Copy `Template/translation-template.json` into the folder above it and rename it to a language code, for example `de.json`. The `Template` folder itself is not read.
2. Put the language's own name in `"language"` (for example `"Deutsch"`).
3. Fill in the strings. Each key is the English text and must stay unchanged; the value is the translation. Empty values are shown in English, so a partial translation works.
4. Keep every `{}` placeholder and every `\n` line break. `{0}`, `{1}` … can be used to change the order of placeholders.
5. Save the file as UTF-8.

```json
{
  "language": "Deutsch",
  "strings": {
    "Settings": "Einstellungen",
    "Equipped armor": ""
  }
}
```

**Fonts:** the menus are drawn by SKSE Menu Framework, which only has the characters of its chosen font. Languages with other scripts need its matching font enabled, or the text shows as `???`. For Japanese, set this in `SKSE/Plugins/SKSEMenuFramework.ini` (or in its in-game settings) and restart:

```ini
[Fonts]
PrimaryFont = Futura Condensed (JA)
EnableJapanese = true
```

This uses the Japanese font that comes with the game. The font choice applies to every mod that uses SKSE Menu Framework.

---

## Where settings are stored

| What | Where | Scope |
|---|---|---|
| Global settings | `Data/SKSE/Plugins/DynamicClippingFix.ini` | All saves |
| Per-armor settings (shared) | `Data/SKSE/Plugins/DynamicClippingFix_Overrides.json` | All saves |
| Per-armor settings (this save) | SKSE co-save (`.skse` next to the save) | One save |
| Selected actors | SKSE co-save | One save |
| Glow, Show armor, painter pose | Nowhere – memory only | Until a save is loaded |

**Which value wins** for an armor piece or shape:

1. This save's own setting, if it has one.
2. The shared file entry for the piece.
3. The shared file entry for the piece's **base armor** (for enchanted or tempered copies made in game).
4. The default (Auto, on).

Loading an older save that has no co-save data falls back to the shared file automatically. Armor created in game (no plugin entry) can only be set per save.

---

## INI reference

`Data/SKSE/Plugins/DynamicClippingFix.ini`, section `[Settings]`. Everything here can also be set from the menu.

| Key | Default | Range / values |
|---|---|---|
| `Mode` | `1` | 0 player only · 1 player + selected · 2 all nearby |
| `IncludePlayer` | `1` | 0 / 1 |
| `CullEnabled` | `1` | 0 / 1 |
| `InflateEnabled` | `1` | 0 / 1 |
| `TorsoMode` | `0` | Auto shapes: 0 hide body · 1 push out |
| `MatchBones` | `1` | 0 / 1 |
| `WatchRebuilds` | `1` | 0 / 1 |
| `CoverDistance` | `3.00` | 0.1 – 20 |
| `LimbCoverDistance` | `1.50` | 0.1 – 10 |
| `CullMargin` | `2.00` | 0 – 20 |
| `GapMarginFactor` | `1.00` | 0 – 10 |
| `PushStyle` | `0` | 0 follow the body · 1 even |
| `Clearance` | `0.25` | 0 – 5 |
| `InflateSearch` | `4.00` | 0.1 – 20 |
| `SmoothRadius` | `1.50` | 0 – 20 |
| `MaxPush` | `4.00` | 0 – 20 |
| `MaxDepth` | `1.50` | 0.1 – 20 |
| `HandsFeetSeparate` | `1` | 0 / 1 |
| `HandsFeetClearance` | `0.10` | 0 – 5 |
| `HandsFeetMaxPush` | `0.50` | 0 – 20 (0 = never push) |
| `HandsFeetMaxDepth` | `0.50` | 0.1 – 20 |
| `AlphaPiecesPush` | `1` | 0 / 1 – Auto: see-through shapes are pushed out instead of hiding the body |
| `UpdateOnMorphChange` | `1` | 0 / 1 |
| `MorphUpdateDelay` | `1.00` | 0.2 – 10 seconds |
| `PostLoadRefreshDelay` | `5.0` | 0 – 30 seconds (0 = off) |
| `Hotkey` | `0x42` | DirectInput scan code (F8) |
| `Language` | `en` | language code = translation file name |
| `BodyShapeNames` | `3BA,BaseShape,CBBE,UBE,BHUNP,Body` | comma separated |
| `IgnoreShapeNames` | `cape,cloak,hair,virtual,collar` | comma separated |
| `ExcludeSlots` | `35,36,42` | slot numbers 30–61 |
| `HighlightColor` | `00E5FF` | glow color, RRGGBB |
| `HighlightShaderSource` | *(empty)* | effect shader to copy for the glow: EditorID or `Plugin.esp\|LocalID`; empty tries a few vanilla ones |

Distances are in Skyrim units (about 1.4 cm each).

---

## Shared settings file format

`DynamicClippingFix_Overrides.json` is written by the menu, but can be edited by hand (use **Reload shared file** afterwards). Armor is keyed by `Plugin.esp|LocalFormID` (6 hex digits), so entries survive load order changes.

```json
{
  "version": 1,
  "armors": {
    "Dark Elf Beastmaster.esp|000805": {
      "name": "Dark Elf Beastmaster - Top",
      "mode": "Auto",
      "enabled": true,
      "shapes": {
        "top": "Hide body",
        "navel": "Push out"
      },
      "shapesEnabled": {
        "navel": false
      },
      "keepVisible": {
        "BaseShape": [
          {
            "vertexCount": 32512,
            "triangleCount": 63180,
            "signature": "9A3F0C51D2E87B44",
            "vertices": "1200-1260,1300,1302-1340"
          },
          {
            "vertexCount": 18712,
            "triangleCount": 36066,
            "signature": "1C77E0A4B95D2F03",
            "vertices": "..."
          }
        ],
        "3BA": [
          {
            "vertexCount": 29000,
            "triangleCount": 56000,
            "signature": "...",
            "vertices": "..."
          }
        ]
      }
    }
  }
}
```

| Field | Meaning |
|---|---|
| `name` | Readable name, for your reference only. |
| `mode` | Whole-piece mode: `Auto`, `Hide body`, `Push out`, `Off`. |
| `enabled` | *Fix this piece*. |
| `shapes` | Per-shape mode, keyed by shape name as shown on the Equipped armor page (form IDs inside shape names are stored as `(Plugin.esp\|LocalID)` so they survive load order changes). |
| `shapesEnabled` | Per-shape on/off. |
| `keepVisible` | Painted masks per body shape name, one per body build: the body's vertex count, triangle count and signature, and the painted vertex numbers as ranges. A single object instead of a list (older files) is still read. |

All fields are optional; anything missing uses the default.

---

## Compatibility

- **Body morph mods** (OBody, RaceMenu sliders, others using RaceMenu's BodyMorph interface): supported. The plugin watches morph updates and recomputes after they settle.
- **Mods that rebuild body or armor meshes at runtime**: the plugin notices when a shape is replaced and redoes it (*Redo shapes other mods rebuild*). If another mod replaces a shape the plugin already changed, that shape is left alone rather than fought over.
- **Physics (SMP/CBPC)**: only the mesh data the game draws is changed; physics bones are untouched. Physics proxy shapes without a lighting shader are ignored.
- **[Penetration Physics](https://www.nexusmods.com/skyrimspecialedition/mods/172002)**: its cum layers are never touched (see *Shapes that are never touched*).
- **RaceMenu overlays** (tattoos, body paint): never touched; on the body they follow the culling.
- **Mesh replacers and body types**: work as long as the body's shape name matches one of the *Body shapes* names.
- **VR**: not tested. The idle-camera protection is disabled in VR.

---

## Troubleshooting

**Log file:** `Documents/My Games/Skyrim Special Edition/SKSE/DynamicClippingFix.log`. Each pass lists the body, every shape and what happened to it (triangles hidden, vertices pushed, or why something was skipped).

| Problem | Try |
|---|---|
| Body still pokes through a piece | Set the shape to *Hide body* on the Equipped armor page, or raise *Cover distance*. |
| Holes at a piece's edges | Raise *Edge margin* or *Extra margin per unit of gap*. |
| Too much body hidden (e.g. a gap under the chest) | Paint a keep-visible mask for the piece, or set it to *Push out*. |
| Lace / sheer piece shows no body underneath | Keep *See-through shapes are pushed out instead of hiding the body* on, or set the shape to *Push out*. |
| Glove fingers or boots bulge | Lower the *Hands/feet* limits, or set *Hands/feet maximum push* to 0. |
| A piece is pushed in odd directions | Switch *Push style* to *Even*, or lower *Maximum push*. |
| Nothing happens for an NPC | Check *Who is affected*, or aim at them and press the toggle key. |
| A mask doesn't apply | The worn body is a different shape name or build from the one it was painted on – the log says so, and the Edit button shows masks stored for other builds. Paint one for the current body; the others are kept. |
| Menu text shows as `???` | The language needs a font SKSE Menu Framework doesn't have selected – see the *Fonts* note under [Translations](#translations). |
| A shape is missing from the Equipped armor page | It has no lighting shader, or is a Penetration Physics / RaceMenu overlay layer – these are never touched. The log names them on the slot's line. |
| Shared settings don't apply | Check that this save doesn't have its own settings for the piece (label says `this save`) – use **Use shared settings**. |

---

## Credits

- [SKSE Menu Framework](https://www.nexusmods.com/skyrimspecialedition/mods/120352) by QTR-Modding – the plugin's menus and mask painter window use its API. Its API header, [`src/API/SKSEMenuFramework.h`](src/API/SKSEMenuFramework.h) (from [SKSE-Menu-Framework-3-API](https://github.com/QTR-Modding/SKSE-Menu-Framework-3-API)), is included without changes under the GNU Lesser General Public License v2.1 – see [`src/API/SKSEMenuFramework.LICENSE`](src/API/SKSEMenuFramework.LICENSE).
- [CommonLibSSE-NG](https://github.com/alandtse/CommonLibSSE-NG) – reverse-engineered Skyrim and SKSE library.

## License

Dynamic Clipping Fix is licensed under the GNU General Public License v3.0 – see [`LICENSE`](LICENSE). The bundled SKSE Menu Framework header keeps its own license (LGPL v2.1).

---
