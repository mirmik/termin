# Painting tile maps

1. Import `.sprite` assets for the tiles you want to paint. In the Project browser, create a **Tile Set**, then create a **Tile Map** and choose that tile set.
2. Select the XZ, XY or custom work plane and drag the `.tilemap` file from the project into the viewport. The map uses that pose when placed. You can also add `TileMapRenderer2D` to an entity and choose an existing map in its **Tile Map** field.
3. Select the entity and its `TileMapRenderer2D` component. In the tile controls, choose a **Sprite** and click **Add Tile**. Repeat for each reusable tile.
4. Choose a layer, tile and **Brush**. Click or drag in the viewport. Use **Erase** to remove cells and **Picker** to copy a cell's tile and orientation. **Fill** replaces a connected region of equal cells. Empty fills stay within allocated chunks, or fill just the clicked chunk when it has no cells. Escape returns to ordinary viewport selection.
5. Use **+** beside the layer selector to add another layer. **Sort Layer**, **Draw Order** and **Visible** control its presentation. **Flip X**, **Flip Y** and **Rotation** apply to the cells you paint next.

Completed strokes save the shared `.tilemap` asset immediately. Save the scene to retain the entity, its transform and its reference to the map. All instances sharing the asset display the edits. Change the cell size or supply collision metadata in the map and set descriptors respectively. Runtime packaging follows the map, set, sprite and texture references automatically.

## Smoke test

Paint two layers with distinct tiles and draw orders. Drag over a chunk boundary at a multiple of 16 cells, erase a cell, fill a region, pick a rotated cell, and confirm the next stroke uses its orientation. Save and reopen the scene. Move or rotate the tile map entity and confirm new strokes land on the rendered grid. Package the scene and compare both layers in the player.
