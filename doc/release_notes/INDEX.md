# Release index

| Release | Tag commit | Published | Asset builds | Commit range | Notes |
|---|---|---|---|---|---|
| v1.0.0 | 0ee18012 | 2026-06-22 | - | `v1-legacy..v1.0.0` | GitHub release body |
| v1.1.0 | 827bc8a0 | 2026-10-12 | - | `v1.0.0..v1.1.0` | GitHub release body |
| v1.2.0 | 6746cb5b | 2026-10-26 | 115-118 | `v1.1.0..v1.2.0` | GitHub release body |
| v1.3.0 | f9ca4a23 (assets built from it) | 2026-11-10 | 119-122 Windows, 123 Linux/macOS | `bd2eb677..v1.3.0` (after the 1.2 refresh) | [v1.3.0.md](v1.3.0.md); tickets #962-#965, #948, #945, #947, #940-#941, #921, #924, #919-#920, #918, #912 (rounds), #906-#911, #913-#915, #922, #900, #899, #893, #788 (jdbook), #742 (part) |
| v1.4.0 | 3b04f541 (Windows assets), 78a91548 (Linux/macOS assets) | 2026-12-06 | 124-127 Windows, 128 Linux/macOS | `v1.3.0..v1.4.0` | [v1.4.0.md](v1.4.0.md); tickets #1273-#1281 and the SCENE series (merge 2bbc87f6), #1380, #1393, #1405, #1406, #1430, #1434, #1370, #1454, #1450, #1185, #1407, #1181 (part, rest #1479), #1213, #1474, #1308, #1321, #912, #742; security: Node Bus directory (0012aa6b) |

Recorded after the fact on 2026-11-03: for v1.2.0 the asset builds 115-118
were built the same day as the tag, but the exact source commit of the assets
was not written down (the box refresh used `bd2eb677`, after the tag). From
the next release on, every row names the exact commit the assets were built
from.
