# Dynamic Clipping Fix

**Version 1.1.1 (release)** · SKSE plugin for Skyrim Special Edition / Anniversary Edition · by RayzarSkyrim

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
  - [Pushing in tight areas (crotch, folds)](#pushing-in-tight-areas-crotch-folds)
  - [Bone weight matching](#bone-weight-matching)
- [The menu](#the-menu)
  - [Settings page](#settings-page)
  - [Nearby actors page](#nearby-actors-page)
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
7. **(EXPERIMENTAL)** Some mods update a shape's vertices in place instead of rebuilding it, which wipes the push without any notice. Pushed shapes are checked for this whenever a rebuild is reported, and every few seconds (3 by default, adjustable); a lost push is put back, and a refresh never subtracts a push that is no longer there, so pieces no longer sink into the body and pop back out after a morph update.
8. **Bone weights (EXPERIMENTAL, optional, off by default):** pieces can also take the body's bone weights where they sit close to it, so they move with the body in animations instead of drifting into it (see [Bone weight matching](#bone-weight-matching)).
9. The player is always handled at once. Other actors are started one after another, with at most three being computed at the same time, so entering a busy place with *All nearby actors* on spreads the work over a few seconds instead of one frame. When an actor unloads, its mesh copies are released.
10. When a piece of armor that hides the body is taken off, or swapped for another piece, the hidden body is brought up to date after a fraction of a second (not for body armor, which replaces the body shape itself). Everything else waits until the new shapes and morphs have settled (1.5 seconds after the last change, and never held back longer than about 3 seconds by further changes). After a loading screen the wait starts when the screen closes.

**Shapes that are never touched**, whatever their mode, the name lists or the settings files say. They are not listed on the Equipped armor page, and the log names them on each slot's line:

- Shapes without a lighting shader – physics and collision proxies such as `VirtualBody`, `VirtualGround` or SMP `boxfull` shapes, and effect layers.
- Cum layers added by [Penetration Physics](https://www.nexusmods.com/skyrimspecialedition/mods/172002) (`PPA Fluid [...]`). They are copies of the mesh they cover; pushing them would lift the cum off the skin or the armor.
- RaceMenu overlays (`... [Ovl0]`, `... [SOvl0]`). RaceMenu normally attaches them outside the worn armor, sharing the body's skin data, so they follow the culling by themselves; this only guards against setups that put them inside an armor.
- **Genital addons** of Schlongs of Skyrim and The New Gentleman: never changed, never hidden under, and – by default – never used as body surface, so nearby pieces are not pushed off them and take no bone weights from them (the addon bends and moves on its own bones, so its rest pose says little about where it is). An item counts as an addon when it carries one of the *Genital addons: armor keywords* (default `SOS_Genitals`, `TNG_AddonMale`, `TNG_AddonFemale`), is in Schlongs of Skyrim's genital armor list, or is attached to the skin in slot 52 (where The New Gentleman puts it); single shapes count by *Genital addons: shape names*. Schlongs of Skyrim underwear (`SOS_Underwear`) is fixed normally.

**Meshes split into partitions:** some outfits keep a separate copy of their vertices for each partition while all partitions draw from one buffer on the graphics card. These are pushed too: each vertex gets one push (from the partition that draws it, the largest if several do), written into every copy.

Jewelry slots (35 amulet, 36 ring, 42 circlet) are left alone in Auto mode by default. Hands and feet have their own, smaller push limits so glove fingers and toe caps don't balloon.

### Pushing in tight areas (crotch, folds)

New in 1.0.4. The crotch is the hardest place to push a piece out cleanly: the piece wraps between the legs, the body has an opening there for its genital and anus shapes, and some outfits bring partial skin pieces (such as a separate thighs shape). Pushing now handles this as follows:

- **Openings are closed for pushing.** Where a body shape has an opening that a shape listed under *Body shapes never pushed against* fills (the genital and anus shapes of 3BA and BHUNP), a flat lid is laid across the opening. It is used as body surface for pushing only – never shown and never hidden – so pieces are pushed over the opening instead of into it.
- **Edges of partial body pieces are not misread.** A piece point beside the open edge of a partial skin piece (thighs, hands, feet) is no longer taken as being deep inside the body.
- **Isolated spikes are dropped.** A single point that would need more than *Maximum push* while its neighbours need far less is a misreading: it takes its neighbours' push instead of being held out at the maximum.
- **Tight areas are pushed as one smooth layer.** Where neighbouring points would be pushed in clearly different directions (the crotch and similar folds), the push is recalculated as a smooth field that still clears the body, fading into the normal result around it. Both push styles use this.
- **Stacked layers stay in order.** Where a piece has two layers of its own fabric over the same stretch of body (a doubled gusset, folds, hems), the outer layer is kept outside the inner one, so the inner side never shows through. The two sides of a strip pressed into a crease are not treated as layers.
- **The pushed crotch area follows the body's bone weights.** Pushed vertices in the crotch area take the body's bone weights there (even with bone weight matching switched off), so the push keeps its direction in poses with the legs apart instead of folding where the piece follows each thigh separately. That area no longer follows the piece's own genital physics bones.
- Identical copies of a body shape (an outfit attached for two slots) are used once as body surface.

The first two can be switched off on the Settings page (*Close the openings left by body shapes never pushed against*, *Body weights for the pushed crotch area*).

### Bone weight matching

> **EXPERIMENTAL.** New in 1.0.2 and not yet widely tested. Leave it off unless a piece clips in animation, and report anything odd with the log.

Culling and pushing fix clipping in the default pose. In animation, a piece can still clip if its vertices follow different bones than the body under them. With bone weight matching switched on, each piece vertex close to the body takes the body's bone weights at the nearest body point, so the two move together.

- **Off by default.** Switch it on for everything on the Settings page, or per piece and per shape on the Equipped armor page (*Default* follows the next level up: shape → piece → Settings page). A piece or shape set to *On* uses it even while the main switch is off.
- Works for pieces that **hide the body** and pieces that are **pushed out**. Hide-body pieces get their own copy of the mesh for this, like pushed pieces.
- **Only bones both meshes use** are matched, compared by the skeleton bone itself rather than by name, so an armor's own physics copy of a bone is never mistaken for the body's.
- **Physics bones are left alone.** Bones listed under *Physics bones* (default: SMP's renamed copies, `hdtSSEPhysics_AutoRename`) are never copied from the body; the piece's weights on them, and on bones the body doesn't use (skirt, cape or other piece-only bones), are kept. Vertices mostly moved by such bones are not changed.
- **Left alone where the body moves differently:** if more than a set share of the body's weight at that point is on bones the piece doesn't have (or on physics bones), the vertex keeps its own weights – a partial copy would move differently from the body.
- **Full match** within *Full match within* of the body, fading back to the piece's own weights over *Fade out over*. Positions are not moved: the game stores skinned vertices in the default pose, so new weights change only how a vertex follows the skeleton.
- Weights are written only in the form the game already uses for that mesh (checked against the mesh's own skin data); if that can't be confirmed, the shape's weights are left unchanged and the log says so. At most four bones per vertex, and only bones its partition can address.
- Like the push, matched weights are put back when another mod rebuilds or rewrites the shape (RaceMenu body morphs included), and they are undone when the piece is unequipped, switched off or set back.

---

## The menu

Open **SKSE Menu Framework** and choose **Dynamic Clipping Fix**. There are three pages.

### Settings page

**General**

| Setting | What it does |
|---|---|
| Language | Language of this mod's menus (see [Translations](#translations)). Takes effect at once and is saved right away. The section names in SKSE Menu Framework's list change after restarting the game. |
| Fix enabled | Switches the whole fix on or off, at any time. **Off:** shapes in Auto mode are left alone; pieces and shapes given their own mode, or switched on, on the Equipped armor page are still fixed – both this save's settings and the shared file's. Stored in the shared file (`fixEnabled`), so it applies to every save. |
| On/off key | Key for *Fix enabled* in game. **Set key** waits for the next key (Esc cancels); **Unbind** removes it, so only the checkbox switches the fix. Unbound by default. |
| Hide the body under pieces (culling) | Master switch for hiding body triangles. |
| Push pieces out of the body | Master switch for pushing armor outward. |
| Outfit shapes in Auto mode | *Hide the body under them* or *Push them out*. Shapes given their own mode on the Equipped armor page keep it. |
| Who is affected | *Player only*, *Player + selected actors* (actors set to **On**), or *All nearby actors* (every humanoid NPC, except actors set to **Off**; animals and creatures are only handled when set to **On** with the actor toggle key). Actors are set on the [Nearby actors page](#nearby-actors-page) or with the actor toggle key. |
| Redo shapes other mods rebuild | Re-applies the fix after RaceMenu body morph updates, equipping, closing inventory-type menus and 3D updates. |
| Check for silent rewrites every (s) | EXPERIMENTAL. Shown under *Redo shapes other mods rebuild*. Every this many seconds, the shapes this mod changed are checked for vertices another mod rewrote in place without any notice (for example RaceMenu versions without the shape callback updating body morphs). A lost push is put back. 0 = off. |
| Update after body morph changes / Delay | Recomputes once morph updates have stopped for the delay. |
| Refresh after loading a save | Seconds after a save loads before everyone handled is fully redone once (0 = off). |
| Include the player | Whether the player is handled. |
| Actor toggle key | Default F8. Aim at an actor and press it to switch them between handled and not handled, in this save. **Set key** / **Unbind** as for the on/off key. |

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
| Close the openings left by body shapes never pushed against | **On** by default. Lays a flat lid across the body's genital and anus openings, used for pushing only, so pieces are not pushed into the hole. See [Pushing in tight areas](#pushing-in-tight-areas-crotch-folds). |
| Hands and feet | Separate clearance, maximum push and maximum depth for parts weighted to hand, finger, foot and toe bones. |

**Bone weights (animation clipping)** – EXPERIMENTAL, see [Bone weight matching](#bone-weight-matching)

| Setting | What it does |
|---|---|
| Match armor bone weights to the body | Main switch, **off** by default. Pieces and shapes set to *On* on the Equipped armor page use it anyway. |
| Full match within | Piece vertices this close to the body take the body's weights completely. |
| Fade out over | Further out, the match fades back to the piece's own weights over this distance. |
| Leave alone where the body uses other bones (share) | A vertex is left as it is when more than this share of the body's weight there is on bones the piece doesn't have, or on physics bones. |
| Physics bones (never matched) | Bone names driven by physics (comma separated, partial, not case-sensitive). The piece's weights on them are kept. |
| Body weights for the pushed crotch area | **On** by default, independent of the main switch. Pushed vertices in the crotch area take the body's bone weights, so the push keeps its direction with the legs apart. |

**Shape names** (comma separated, partial, not case-sensitive)

| Field | Default | Meaning |
|---|---|---|
| Body shapes | `3BA,BaseShape,CBBE,UBE,BHUNP,Body` | Names that identify the body. |
| Body shapes never pushed against | `BaseShapeVagina,BaseShapeAnus,3BA_Vagina,3BA_Anus` | Body shapes that pieces are never pushed out of and never take bone weights from – by default the genital and anus shapes of 3BA and BHUNP, which made panties bulge or explode. They are still hidden under pieces that cover them. |
| Off in Auto mode | `cape,cloak,hair,virtual,collar` | Auto shapes left alone entirely. |
| Off in Auto mode: slots | `35,36,42` | Equipment slots left alone in Auto mode. Items that also use slot 32 are not excluded. |

**Genital addons (Schlongs of Skyrim, The New Gentleman)**

| Field | Default | Meaning |
|---|---|---|
| Genital addons: armor keywords | `SOS_Genitals,TNG_AddonMale,TNG_AddonFemale` | Keyword EditorIDs (exact, not case-sensitive) that mark an item as a genital addon. |
| Genital addons: shape names | `MaleGenitals,Schlong` | Shape names (partial) treated as genital addons in any item. |
| Use genital addons as body surface | Off | On: their skin shapes count as body, so nearby pieces are pushed off them (in their rest pose). They are never changed either way. |

**Save and apply** writes the INI and reprocesses everyone. **Reapply now** reprocesses without saving.

The bottom of the page lists the actors set in this save (On or Off) and the latest result for each; **Remove** sets one back to Default.

### Nearby actors page

New in 1.1.0. Lists the people around the player and lets the fix be switched on or off for each of them. Only humanoid races are listed (races with the `ActorTypeNPC` keyword: the vanilla races, and modded or custom follower races built on them); creatures such as wolves and scamps wear no armor and are left out.

- The page **scans once each time it is opened**. **Scan radius** (game units, about 70 per metre; default 3000) sets how far; press **Rescan** after changing it.
- Each actor shows its distance, a **Fix** choice – *Default* (follows *Who is affected*), *On* or *Off* – whether it is handled now and where that comes from, and the latest result.
- **Changes apply to:**
  - **This save** – stored in the SKSE co-save.
  - **All saves, this actor** – stored in the shared file under `actors`, by the actor's reference (`Plugin.esp|LocalID`), so the same NPC is set in every save.
  - **All saves, every actor of this NPC** – stored under `actorBases`, by the base NPC: every actor made from it follows (all Whiterun Guards, the same bandit type spawned from a leveled list...).
- **Which value wins:** this save, then the actor's shared entry, then its NPC's shared entry, then *Who is affected*. Under *Player only*, actor settings are kept but not used.
- Actors created in game (summons, some spawns) have no stable key and can only be set per save. The player is always set with *Include the player*.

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
| Bone weights | [Bone weight matching](#bone-weight-matching) for the piece: *Default* (follows the Settings page, shown in brackets), *On* or *Off*. |
| Glow piece | Highlights the piece in game. Visual aid only – never saved, cleared when a save is loaded. |
| Save this piece to the shared file | Copies this piece's current settings (modes, toggles and masks) into the shared file and drops this save's own settings for it. |
| Paint / Edit keep-visible mask | Opens the [mask painter](#keep-visible-mask-painter). |
| Use shared settings | Drops this save's own settings for the piece. |

For each shape: an on/off toggle, a mode, a bone weights choice (*Default* follows the piece), a **Glow** checkbox, and its vertex count. Shapes with matched weights say so, with the number of vertices changed. The label in brackets shows where each value comes from: `default`, `shared`, `shared, from base armor` or `this save`.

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
| Fix on/off (*Fix enabled*) | `Data/SKSE/Plugins/DynamicClippingFix_Overrides.json` | All saves |
| Per-actor fix (shared) | `Data/SKSE/Plugins/DynamicClippingFix_Overrides.json` | All saves |
| Per-actor fix (this save) | SKSE co-save | One save |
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
| `Mode` | `1` | 0 player only · 1 player + actors set On · 2 all nearby (except actors set Off) |
| `IncludePlayer` | `1` | 0 / 1 |
| `CullEnabled` | `1` | 0 / 1 |
| `InflateEnabled` | `1` | 0 / 1 |
| `TorsoMode` | `0` | Auto shapes: 0 hide body · 1 push out |
| `MatchBones` | `1` | 0 / 1 |
| `WatchRebuilds` | `1` | 0 / 1 |
| `PeriodicCheckInterval` | `3.0` | 0 – 30 seconds (0 = off); only while `WatchRebuilds` is on |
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
| `Hotkey` | `0x42` | actor toggle key, DirectInput scan code (F8); `0x00` = unbound |
| `GlobalToggleHotkey` | `0x00` | key for *Fix enabled*; `0x00` = unbound |
| `NearbyScanRadius` | `3000` | 100 – 20000 game units |
| `GenitalAddonKeywords` | `SOS_Genitals,TNG_AddonMale,TNG_AddonFemale` | keyword EditorIDs, comma separated |
| `GenitalAddonShapeNames` | `MaleGenitals,Schlong` | comma separated |
| `GenitalAddonsAsBodySurface` | `0` | 0 / 1 |
| `Language` | `en` | language code = translation file name |
| `BodyShapeNames` | `3BA,BaseShape,CBBE,UBE,BHUNP,Body` | comma separated |
| `IgnoreShapeNames` | `cape,cloak,hair,virtual,collar` | comma separated |
| `NotBodySurfaceNames` | `BaseShapeVagina,BaseShapeAnus,3BA_Vagina,3BA_Anus` | comma separated |
| `FillBodyHoles` | `1` | 0 / 1 – close the openings those shapes leave in the body, for pushing only |
| `CrotchBodyWeights` | `1` | 0 / 1 – pushed crotch area takes the body's bone weights |
| `ExcludeSlots` | `35,36,42` | slot numbers 30–61 |
| `HighlightColor` | `00E5FF` | glow color, RRGGBB |
| `BoneWeightMatching` | `0` | 0 / 1 – main switch for [bone weight matching](#bone-weight-matching) |
| `BoneWeightDistance` | `1.50` | 0 – 10 |
| `BoneWeightFade` | `1.50` | 0 – 10 |
| `BoneWeightMaxLost` | `0.30` | 0 – 1 |
| `PhysicsBoneNames` | `hdtSSEPhysics_AutoRename` | comma separated |
| `HighlightShaderSource` | *(empty)* | effect shader to copy for the glow: EditorID or `Plugin.esp\|LocalID`; empty tries a few vanilla ones |

Distances are in Skyrim units (about 1.4 cm each).

---

## Shared settings file format

`DynamicClippingFix_Overrides.json` is written by the menu, but can be edited by hand (use **Reload shared file** afterwards). Armor is keyed by `Plugin.esp|LocalFormID` (6 hex digits), so entries survive load order changes.

```json
{
  "version": 1,
  "fixEnabled": true,
  "actors": {
    "Skyrim.esm|0A2C94": { "name": "Lydia", "fix": true }
  },
  "actorBases": {
    "Skyrim.esm|01B3C6": { "name": "Whiterun Guard", "fix": false }
  },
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
      "boneWeights": true,
      "shapesBoneWeights": {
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
| `fixEnabled` | *Fix enabled* (top level; missing = on). |
| `actors` / `actorBases` | Per-actor fix (`fix`: `true` / `false`), by the actor's reference or by its base NPC. `name` is for your reference only. |
| `name` | Readable name, for your reference only. |
| `mode` | Whole-piece mode: `Auto`, `Hide body`, `Push out`, `Off`. |
| `enabled` | *Fix this piece*. |
| `shapes` | Per-shape mode, keyed by shape name as shown on the Equipped armor page (form IDs inside shape names are stored as `(Plugin.esp\|LocalID)` so they survive load order changes). |
| `shapesEnabled` | Per-shape on/off. |
| `boneWeights` | Bone weight matching for the piece (`true` / `false`; missing = the Settings page). |
| `shapesBoneWeights` | Bone weight matching per shape (missing = the piece's setting). |
| `keepVisible` | Painted masks per body shape name, one per body build: the body's vertex count, triangle count and signature, and the painted vertex numbers as ranges. A single object instead of a list (older files) is still read. |

All fields are optional; anything missing uses the default.

---

## Compatibility

- **Body morph mods** (OBody, RaceMenu sliders, others using RaceMenu's BodyMorph interface): supported. The plugin watches morph updates and recomputes after they settle.
- **Mods that rebuild body or armor meshes at runtime**: the plugin notices when a shape is replaced and redoes it (*Redo shapes other mods rebuild*). If another mod replaces a shape the plugin already changed, that shape is left alone rather than fought over.
- **Physics (SMP/CBPC)**: only the mesh data the game draws is changed; physics bones are untouched. With bone weight matching, a piece's weights on physics bones are kept (see *Physics bones*). Physics proxy shapes without a lighting shader are ignored.
- **[Penetration Physics](https://www.nexusmods.com/skyrimspecialedition/mods/172002)**: its cum layers are never touched (see *Shapes that are never touched*).
- **RaceMenu overlays** (tattoos, body paint): never touched; on the body they follow the culling.
- **Mesh replacers and body types**: work as long as the body's shape name matches one of the *Body shapes* names.
- **VR**: not tested. The idle-camera protection is disabled in VR.

---

## Troubleshooting

**Log file:** `Documents/My Games/Skyrim Special Edition/SKSE/DynamicClippingFix.log`. The first pass on an actor lists the body, every shape and what happened to it (triangles hidden, vertices pushed, or why something was skipped). Later passes list this again only when the worn pieces or how they are handled changed (for the player also when settings change); otherwise just the summary is logged.

| Problem | Try |
|---|---|
| Body still pokes through a piece | Set the shape to *Hide body* on the Equipped armor page, or raise *Cover distance*. |
| Holes at a piece's edges | Raise *Edge margin* or *Extra margin per unit of gap*. |
| Too much body hidden (e.g. a gap under the chest) | Paint a keep-visible mask for the piece, or set it to *Push out*. |
| Lace / sheer piece shows no body underneath | Keep *See-through shapes are pushed out instead of hiding the body* on, or set the shape to *Push out*. |
| Glove fingers or boots bulge | Lower the *Hands/feet* limits, or set *Hands/feet maximum push* to 0. |
| Panties or other tight pieces bulge or explode around the crotch | Add the body's genital or anus shape names to *Body shapes never pushed against* (3BA and BHUNP ones are in by default), and keep *Close the openings left by body shapes never pushed against* and *Body weights for the pushed crotch area* on. If an outfit brings its own partial skin pieces (e.g. a separate `Thighs` shape) and still misbehaves, add that name to the list too. |
| A piece clips into the body only while moving (animations) | Switch on *Match armor bone weights to the body*, or set the piece to *On* under *Bone weights*. The log lists how many vertices were matched per shape and why others were left alone. |
| A piece moves oddly after matching bone weights (stretching, physics parts stiff) | Set that shape's *Bone weights* to *Off*, add its physics bones to *Physics bones*, or lower *Full match within*. |
| A piece sinks into the body for a moment after a body morph change, then pops back out | Keep *Redo shapes other mods rebuild* on and lower *Check for silent rewrites every (s)*. |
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
