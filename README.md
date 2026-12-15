# Player Outpost NPCs

A Kenshi plugin for [RE_Kenshi](https://github.com/BFrizzleFoShizzle/RE_Kenshi)
that moves NPCs into the buildings of your own outposts: shopkeepers, barmen,
doctors, guards, farmers, whoever. Pick a faction, a squad and an interior,
and they move in, furnish the place and get on with their lives. Buy and sell
at your own general store, or put a bar in your base.

There are a lot of mods from the before times (before RE_Kenshi) that did their
best to hack outpost NPCs into the game, but they're not great, because vanilla
Kenshi tries really hard to revert the ownership of buildings to the player
faction. That behavior is disabled. Now you can have residents from other factions
in your base, the same way that vanilla towns have Shinobi Thieves or Machinists.

There are no dialog trees or gameplay built around this feature. Just a button
which magically spawns the NPC into the building and assigns ownership.
If someone wants to write a mod like [Player Town Settlers](https://steamcommunity.com/sharedfiles/filedetails/?id=816282176)
that uses this mod as a dependency, let me know and I'll add an API for it.

I am a programmer and I've written mods the old-fashioned way, but this was
mostly written with Claude. I still test and vet the design manually, so feel
free to blast any decisions I made knowing there's an (in)competent human to
blame.

## Requirements

- Kenshi 1.0.65
- [RE_Kenshi](https://github.com/BFrizzleFoShizzle/RE_Kenshi)

## How to use

Select a building in one of your outposts and click **Add resident** in its
info panel (lower left of the screen). It opens a picker:

- **Faction.** Any real faction with someone to offer. Tick boxes show or hide
  allied, neutral and hostile factions. Yes, hostile factions will attack you.
  Normal faction relations apply. Tick **Unlisted factions** to also see the
  factions the game's own factions screen leaves out, and factions with no
  squads of their own. Such a faction gets its own squads of any role, plus
  every squad that has no faction (those take the one you picked).
- **Building.** What the FCS building designation will be: shop, bar, hospital,
  barracks, residential, etc.
- **Squad.** List of squad types for that faction and building designation.
- **Interior.** One of the game's interior presets for this building type,
  defaulting to the squad's own. The number is how many of that faction's towns
  use that squad with that interior, so you can pick an appropriate one. Choose
  **NONE** to keep the furniture that's already built, but make sure the
  building has what the squad needs. A shopkeeper or barman needs a shop
  counter **and** a shopkeeper node ("Node Shopkeeper") to stand at; without
  the node they stand around outside, idle. The presets include one.
- **AI package.** What the squad does. **Squad default** keeps the squad's
  own packages; anything else replaces them with that one package. The list
  leaves out placeholder names, packages meant only to be inherited, and
  packages no squad uses; tick **SHOW ALL AI PACKAGES** to see every one.
- **Squad composition.** Control how many NPCs are created as part of the
  squad. Do you want shopkeepers in your town to have their own guards? Maybe,
  maybe not. Your call.

Press **Add**. The building is handed to that faction, furnished from the
preset, and the squad moves in. Shopkeepers trade, using the preset's shop
counters.

To undo it, select the building and click **Evict** in its panel. The residents and their
housemates leave, the building is yours again, and a preset's furniture and
the shop's own stock and items go with them. Your own furniture stays.

### Changing a resident's AI

Turn on **Show resident AI button** in the settings. A **Resident AI** line
then appears under Evict in the building's panel. It opens a window with the same AI package list,
showing what the chosen package does: its goals for the squad leader, the
squad, the second squad and slaves, with the hours they run and their
priority, including goals inherited from other packages. Press **Apply** to
give the squad that package, or choose **Squad default** to go back to its
own. The choice is kept in your save.

## Limitations

The number one limitation is AI. Squads use their default AI packages unless
you choose another. These *mostly* work fine, but I make no guarantees that
spawned squads won't stand aimlessly or act bizarrely because their AI is
confused by their new home. Evict them and try a different squad type or AI
package. Or mod in a new squad type with compatible AI packages.

A chosen AI package is the squad's only one (that is all the save keeps).
Most town residents have just one anyway, but a squad with several (a raid
squad that patrols, attacks and retreats) loses the others.

Some other details:

- **Opening hours.** Residents behave as they do in their own towns.
  Shopkeepers lock up at night, and guards will tell you to leave. For a shop
  that stays open, choose the **Shop-24hr** AI package.
- **Presets replace your furniture.** Choosing a preset clears the building's
  furniture first; what was in it falls on the floor. Choose NONE to keep it.
- **Bar patrons.** The town does not send regulars to a bar you add: those
  come from a town's own lists. Travellers may look for bars in the towns they
  visit.
- **Squad faction** Some squads belong to a faction of their
  own: "farm shop UC" is Free Traders' even in an Empire Peasants town, so it
  comes out as Free Traders whichever faction you picked it under.

### Importing a save

When importing, NPC buildings in your town will be preserved if **Buildings**
is selected. The interior preset, squad type, squad size, and AI package will
be the same, but the characters and furniture will be recreated from their
templates, the same as in NPC towns.

Buildings you transferred to another faction are carried over with their new
owner. Town squads are recreated in the town when it loads.

## Settings

Options, MODS tab, **Outpost NPCs settings**:

| setting | default |
| --- | --- |
| Show resident buttons | on |
| Debug logging (to `RE_Kenshi_log.txt`) | off |
| Show resident AI button (experimental) | off |
| Show town squads button (experimental) | off |
| Show transfer ownership button (experimental) | off |
| Allow NPCs to work outdoor mines, farms, and wells (experimental) | off |

With **Allow NPCs to work outdoor mines, farms, and wells** on, residents whose
AI package works mines and farms (such as "working mines and farms") use the
mines, farms, wells and refineries outside in your outpost. Crafting and
research benches are left alone.

They are saved to `settings.ini` in the mod's folder.

#### Town squads

Town squads (which the engine calls "bar flies") are squads that don't have
a home building in the town, but still belong to the town: bar patrons, bounty
hunters, vagrants, and some guard groups.

Turn on **Show town squads button** in the settings (experimental).

The **Town squads** menu has two tabs:

- **Add squad.** Pick a faction and a squad, and an AI package. The tick
  boxes choose which squads are listed: **Town squads** (squads which vanilla uses as town squads),
  **Unique recruits** and **Other squads** (every other squad in the game).
  The squad's leader and members are listed below. **Chance
  to replenish per day** is the daily chance that a squad that has died or
  left is replaced. Press **Add**: the squad arrives in town at once.
- **Current squads.** One row per squad added, with **Remove** to send it
  away for good.

Squads are kept in your save. After an import they arrive again as soon as
the town loads.

#### Transferring ownership

Many AI packages will not use a building or furniture which isn't owned by their
faction. To help them out, you can manually transfer ownership of any built
object without an interior to a faction: turrets, camp beds, cages, etc.

Turn on **Show transfer ownership button** in the settings (experimental)
to use it.

## Feedback

Leave me a comment on the Steam workshop if you love it or if something is
broken. If you can, turn on debug logging in the settings, and include the
relevant lines in a bug report. Lines should look like this:

```
98.136 PlayerOutpostNPCs: PON {"e":"add", ...}
```

## Building

`./build.sh` builds on Linux with the Visual C++ 2010 x64 compiler running under
Wine, and copies the DLL into `mod/`, the folder to install
(`tools/install.sh`). It expects a toolchain directory
(default `~/.local/share/kenshi-toolchain`, override with `TOOLCHAIN=`):

- `msroot/`: the VC++ 2010 compiler, headers and libraries unpacked from the
  Windows SDK 7.1
- `deps/`: [KenshiLib_Examples_deps](https://github.com/BFrizzleFoShizzle/KenshiLib_Examples_deps),
  providing KenshiLib and Boost 1.60.0
- `wineprefix/`: a Wine prefix for the compiler

`tools/check_imports.py` checks the DLL's imports against the game's DLLs.
`TRACE=1 ./build.sh` adds the traces used to investigate the game's behaviour.

Source: <https://github.com/mxork/kenshi-PlayerOutpostNPCs>

## License

[GPLv3](LICENSE).
