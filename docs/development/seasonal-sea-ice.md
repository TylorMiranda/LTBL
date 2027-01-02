# Seasonal Sea Ice

Feature: `LTBLSeaIce` ("Seasonal Sea Ice", `src/Features/LTBL/SeaIce.*`, math in `src/Features/SeaIceMath.h`).
Sea ice thins and breaks up through spring, leaves open water in summer, and regrows from late autumn into
winter. The coldest places keep ice all year, and large icebergs always stay.

## Which objects are ice

At data load every `STAT` is sorted by its mesh file name (`SeaIceMath::Classify`). The `_LightSN` and
`_HeavySN` snow variants share the same meshes, so they are found with their plain versions.

| Kind | Meshes | Behaviour |
| --- | --- | --- |
| Iceberg | `IcebergLarge`, `IcebergLedge01`, `DLC2IcebergLarge`, `DLC2IcebergLedge01` | Always stays |
| Small iceberg | `IcebergSmall01/02`, `DLC2IcebergSmall01/02` | Seasonal, melts last |
| Pack floe | `IceFloes01`, `IceFloesSolid01/02` | Seasonal |
| Lake floe | `FrozenMarshIceFloe*` (rivers, lakes, marshes) | Seasonal; only the coldest inland water keeps ice |

Only references in Tamriel (`0x3C`) and Solstheim (`Dragonborn.esm` `0x800`) are managed. Vanilla places
about 1,700 of them; ice in other worldspaces is left as placed.

## Where ice stays through summer

Each piece gets a summer keep share from 0 (thaws completely) to 1 (keeps all its ice):

- **Tamriel sea ice** (pack floes, small icebergs): the largest of
  - the open north of the Sea of Ghosts, rising from y 135,000 to 165,000,
  - the Winterhold and northeastern coast down to the sea north of Windhelm (x from 70,000 to 110,000 and y from 40,000 to 70,000),
  - glacier-fed bays, where Snow Cover's altitude map reads 0.76 to 0.84 along the north coast.
- **Tamriel lake floes:** only where Snow Cover's map reads 0.78 to 0.86.
- **Solstheim:** the snowy north-east (y 85,000 to 100,000 and x 20,000 to 45,000); the south and west thaw.

With these rules the Haafingar coast off Solitude, Dawnstar bay, the Hjaalmarch marshes and the Eastmarch
rivers melt out in summer, while the far north, the Winterhold coast and Solstheim's north-east stay frozen.
Without Snow Cover loaded, the map terms read as zero and only the position rules apply.

## Season

`SeaIceMath::SeasonalCover` uses Snow Cover's season curve (its summer and winter peak months, or Sun's
Height and Morning Star when Snow Cover is off), shifted one month later because the sea lags the air, then
eased from winter weight 0.3 to 0.9. Across the year that gives:

- full ice from Morning Star into First Seed,
- break-up through Rain's Hand and Second Seed,
- open water from Midyear to Frostfall,
- regrowth through Sun's Dusk and Evening Star.

A piece's field coverage is `lerp(summerKeep, 1, seasonalCover)`.

## One piece at a time, shrinking first

Each reference has a fixed melt rank from its FormID (`SeaIceMath::MeltRank`). A floe is present while its
rank is below the coverage, so a field thins piece by piece over weeks instead of vanishing at once. Small
icebergs hold on until coverage falls below 0.6 of their rank.

Before a piece goes, it shrinks (`SeaIceMath::SizeStep`). Over the last 0.12 of coverage above its rank it
steps down from full size through 85%, 70%, 50% and 35%, then melts away; regrowth climbs back the same
steps. Each step also sits the piece a little lower in the water, up to 6 units at 35% (`SinkDepth`). Pieces
ranked inside their place's summer keep never shrink, and large icebergs are never touched.

## Applying it

Every second the feature scans loaded references within 40,000 units of the player on the main thread
(SKSE task):

- **New 3D** (cell attach, load, fast travel): the state is applied at once. It loads at the edge of the
  grid or behind a loading screen.
- **Tracked 3D whose target changed:** the change waits until the piece is out of view: more than 3,000
  units away and off screen with a margin that grows with the piece's size. In VR it only changes beyond
  12,000 units.
- **Hiding** sets the 3D app-culled and removes each collision body from the cell's havok world.
  **Showing** reverses both, under the havok world's write lock.
- **Resizing** culls the piece, detaches its havok (`DetachHavok`), sets the new scale and lowered height on
  the 3D root and the reference's in-memory `refScale`, then rebuilds its havok from the resized 3D
  (`InitHavok`) and shows it again. The collision is rebuilt at the new size, so it always matches what is
  drawn.

Nothing is written to the save. `refScale` is changed directly without `SetScale`, so no change flag is set
and the save never records it; the reference's position is never moved, only its 3D. Each resized piece's
placed scale is remembered for the session and put back when the piece returns to full size. Turning the
feature off brings every loaded piece back to full size and view, and keeps checking until every resized
piece has been put back.

## Settings

- **Seasonal sea ice** (`LTBLSeaIce.Enabled`): on in the Skyrim MAX pack.
