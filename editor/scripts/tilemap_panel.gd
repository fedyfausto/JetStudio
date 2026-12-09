extends VBoxContainer
# Godot's TileMap bottom panel for the selected TileMapLayer. The Tiles tab picks tiles from the tile set image and paints
# them in the 2D view (Paint, Line, Rect, Bucket, Picker, Eraser; right click erases); the TileSet tab marks the tiles
# that collide. The layer's cells live in the scene as Document.encodeTiles() text, edited through `apply`.

const Document := preload("res://scripts/scene_document.gd")
const Style := preload("res://scripts/theme.gd")
const Icons := preload("res://scripts/icons.gd")

# The cells, the tool or the cursor changed: the 2D view draws its preview again.
signal cells_changed

enum Tool { PAINT, LINE, RECT, BUCKET, PICKER, ERASER }
const TOOLS := [["Edit", "Paint (D)\nClick and drag to paint the selected tiles. Right click erases.\nShift: line from the last painted cell."],
	["Line", "Line (L)\nDrag to paint a line of tiles."], ["Rectangle", "Rect (R)\nDrag to fill a rectangle with the selected tiles."],
	["Bucket", "Bucket (B)\nFills the area of identical cells (or, Contiguous off, every such cell)."],
	["ColorPick", "Picker (P)\nClick a cell of the layer to select its tile. Drag to pick a pattern."],
	["Eraser", "Eraser (E)\nClick and drag to erase cells."]]
const TOOL_KEYS := [KEY_D, KEY_L, KEY_R, KEY_B, KEY_P, KEY_E]
# the largest area a bucket fill covers on an empty layer region
const MAX_FILL := 65536

# Callable(mergeKey, final, mutate(layer)): an undoable change of the layer. Nodes are never kept, undo replaces them.
var apply: Callable
var sceneRoot: Callable
# Callable(resPath) -> Image: the tile set image as imported (what the game draws).
var textureImage: Callable

var layerId := 0
var read_only := false
var tool := Tool.PAINT
# the selected tiles of the atlas (a pattern when larger than one tile), in tiles
var selection := Rect2i(0, 0, 1, 1)
var flip_h := false
var flip_v := false
var transpose := false
var contiguous := true
# 1 solid, 2 one-way, 0 none: what a click in the TileSet tab gives a tile
var collisionBrush := 1

var _empty: Label
var _body: VBoxContainer
var _tabs: TabBar
var _toolBar: HBoxContainer
var _toolButtons := []
var _flipH: Button
var _flipV: Button
var _transpose: Button
var _contiguous: CheckBox
var _collisionBar: HBoxContainer
var _brush: OptionButton
var _hint: Label
var _zoom := 2.0
var _scroll: ScrollContainer
var _atlasView: Control
# the tile set image of the layer
var _atlas: Texture2D
var _atlasImage: Image
# the layer's cells, decoded from the text they came from
var _cells := {}
var _cellsText := ""
var _atlasDrag := {}
# a stroke in the 2D view: {button, start, last, erase, key, preview}; after it, {lastPainted} for Shift+click lines
var _stroke := {}
var _strokes := 0
var _hover := Vector2i.ZERO
var _hovering := false


func _ready():
	add_theme_constant_override("separation", 4)
	_empty = Label.new()
	_empty.text = "Select a TileMapLayer to paint its tiles (add one with the + of the Scene dock, and give it a Tile Set image)."
	_empty.add_theme_color_override("font_color", Style.MUTED)
	_empty.autowrap_mode = TextServer.AUTOWRAP_WORD_SMART
	add_child(_empty)
	_body = VBoxContainer.new()
	_body.size_flags_vertical = Control.SIZE_EXPAND_FILL
	add_child(_body)
	var bar := HFlowContainer.new()
	bar.add_theme_constant_override("h_separation", 4)
	bar.add_theme_constant_override("v_separation", 4)
	_body.add_child(bar)
	_tabs = TabBar.new()
	_tabs.focus_mode = Control.FOCUS_NONE
	_tabs.add_tab("Tiles")
	_tabs.add_tab("TileSet")
	_tabs.set_tab_tooltip(0, "Pick tiles from the tile set and paint them in the 2D view")
	_tabs.set_tab_tooltip(1, "Click tiles to choose which ones collide (the TileSet's physics layer)")
	_tabs.tab_changed.connect(func(_i): _updateBars())
	bar.add_child(_tabs)
	bar.add_child(VSeparator.new())
	_toolBar = HBoxContainer.new()
	_toolBar.add_theme_constant_override("separation", 2)
	bar.add_child(_toolBar)
	var group := ButtonGroup.new()

	for i in TOOLS.size():
		var button := _button(_toolBar, TOOLS[i][0], TOOLS[i][1], true)
		button.button_group = group
		button.button_pressed = i == tool
		var index := i
		button.pressed.connect(func(): setTool(index))
		_toolButtons.append(button)

	_toolBar.add_child(VSeparator.new())
	_flipH = _button(_toolBar, "MirrorX", "Flip Horizontally (C)", true)
	_flipH.toggled.connect(func(on): flip_h = on; _changed())
	_flipV = _button(_toolBar, "MirrorY", "Flip Vertically (V)", true)
	_flipV.toggled.connect(func(on): flip_v = on; _changed())
	_transpose = _button(_toolBar, "RotateRight", "Transpose (X): swaps the tiles' axes.\nWith a flip it turns them a quarter: Z and Shift+Z rotate.", true)
	_transpose.toggled.connect(func(on): transpose = on; _changed())
	_contiguous = CheckBox.new()
	_contiguous.text = "Contiguous"
	_contiguous.tooltip_text = "Bucket: fill only the cells connected to the clicked one"
	_contiguous.button_pressed = contiguous
	_contiguous.focus_mode = Control.FOCUS_NONE
	_contiguous.toggled.connect(func(on): contiguous = on)
	_toolBar.add_child(_contiguous)
	_collisionBar = HBoxContainer.new()
	bar.add_child(_collisionBar)
	var brushLabel := Label.new()
	brushLabel.text = "Collision:"
	_collisionBar.add_child(brushLabel)
	_brush = OptionButton.new()

	for i in Document.TILE_COLLISION.size(): _brush.add_item(Document.TILE_COLLISION[i], i)

	_brush.select(collisionBrush)
	_brush.tooltip_text = "What clicking (or dragging over) a tile gives it: Solid is a full-tile collision,\nOne Way a platform bodies only land on from above, None removes it."
	_brush.item_selected.connect(func(i): collisionBrush = i)
	_collisionBar.add_child(_brush)
	var spacer := Control.new()
	spacer.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	bar.add_child(spacer)
	_button(bar, "ZoomLess", "Zoom out the tile set", func(): _setZoom(_zoom / 2.0))
	_button(bar, "ZoomMore", "Zoom in the tile set", func(): _setZoom(_zoom * 2.0))
	_hint = Label.new()
	_hint.add_theme_color_override("font_color", Style.MUTED)
	_hint.add_theme_font_size_override("font_size", 12)
	_hint.clip_text = true
	_body.add_child(_hint)
	_scroll = ScrollContainer.new()
	_scroll.size_flags_vertical = Control.SIZE_EXPAND_FILL
	_body.add_child(_scroll)
	_atlasView = Control.new()
	_atlasView.mouse_filter = Control.MOUSE_FILTER_STOP
	_atlasView.draw.connect(_drawAtlas)
	_atlasView.gui_input.connect(_atlasInput)
	_scroll.add_child(_atlasView)
	_updateBars()
	refresh()


func _button(parent: Control, icon: String, tooltip: String, toggle_or_action: Variant) -> Button:
	var button := Button.new()
	button.theme_type_variation = "FlatButton"
	button.icon = Icons.get_icon(icon)

	if button.icon == null: button.text = icon

	button.tooltip_text = tooltip
	button.focus_mode = Control.FOCUS_NONE

	if toggle_or_action is Callable: button.pressed.connect(toggle_or_action)
	else: button.toggle_mode = bool(toggle_or_action)

	parent.add_child(button)
	return button


func edit(id: int):
	if id != layerId: _stroke = {}

	layerId = id
	refresh()


func layer() -> Dictionary:
	if layerId <= 0 or not sceneRoot.is_valid(): return {}

	var node: Dictionary = Document.find(sceneRoot.call(), layerId)
	return node if str(node.get("type", "")) == "TileMapLayer" else {}


# The atlas and the cells, again from the scene (after undo, a new tile set image, another layer...).
func refresh():
	if _body == null: return

	var node := layer()
	_empty.visible = node.is_empty()
	_body.visible = not node.is_empty()

	if node.is_empty():
		_cells = {}
		_cellsText = ""
		_atlas = null
		_atlasImage = null
		return

	var text := str(node.get("tile_map_data", ""))

	if text != _cellsText:
		_cells = Document.decodeTiles(node)
		_cellsText = text

	var image: Image = textureImage.call(str(node.get("texture", ""))) if textureImage.is_valid() else null

	if image != _atlasImage:
		_atlasImage = image
		_atlas = ImageTexture.create_from_image(image) if image != null else null

	var columns := _columns()
	var rows := _rows()

	if columns > 0 and rows > 0:
		selection = Rect2i(mini(selection.position.x, columns - 1), mini(selection.position.y, rows - 1), selection.size.x, selection.size.y)
		selection.size = Vector2i(clampi(selection.size.x, 1, columns - selection.position.x), clampi(selection.size.y, 1, rows - selection.position.y))

	_changed()


# Whether the 2D view paints with the panel's tools instead of selecting and moving.
func painting() -> bool:
	return visible and not read_only and _tabs != null and _tabs.current_tab == 0 and not layer().is_empty()


func setTool(index: int):
	tool = index

	if index < _toolButtons.size(): _toolButtons[index].button_pressed = true

	_updateBars()


func _updateBars():
	if _tabs == null: return

	var tiles := _tabs.current_tab == 0
	_toolBar.visible = tiles
	_collisionBar.visible = not tiles
	_contiguous.visible = tool == Tool.BUCKET
	_changed()


func _changed():
	if _hint == null: return

	var node := layer()

	if node.is_empty(): return

	var size := _tileSize()

	if _atlas == null:
		_hint.text = "Give the layer a Tile Set image in the Inspector (tiles of %d×%d px)." % [size.x, size.y]
	elif _tabs.current_tab == 1:
		_hint.text = "Click or drag over tiles to set their collision (%s). Blue: solid; orange line: one way." % Document.TILE_COLLISION[collisionBrush]
	else:
		var tile := selection.position
		_hint.text = "%d cells · tile (%d, %d)%s · paint in the 2D view; right click erases, Ctrl+wheel zooms the tile set" % [_cells.size(),
			tile.x, tile.y, (" · pattern %d×%d" % [selection.size.x, selection.size.y]) if selection.size != Vector2i.ONE else ""]

	var shown := Vector2(_atlas.get_size()) * _zoom if _atlas != null else Vector2.ZERO
	_atlasView.custom_minimum_size = shown + Vector2(8, 8)
	_atlasView.queue_redraw()
	cells_changed.emit()



func _setZoom(value: float):
	_zoom = clampf(value, 0.5, 16.0)
	_changed()


func _tileSize() -> Vector2i:
	var t: Array = layer().get("tile_size", [16, 16])
	return Vector2i(maxi(1, int(t[0])), maxi(1, int(t[1])))


func _columns() -> int:
	return _atlas.get_width() / _tileSize().x if _atlas != null else 0


func _rows() -> int:
	return _atlas.get_height() / _tileSize().y if _atlas != null else 0


# --- the tile set image -------------------------------------------------------------------------------------------

func _atlasOrigin() -> Vector2:
	return Vector2(4, 4)


func _tileAt(at: Vector2) -> Vector2i:
	var size := Vector2(_tileSize()) * _zoom
	var local := (at - _atlasOrigin()) / size
	return Vector2i(floori(local.x), floori(local.y))


func _drawAtlas():
	if _atlas == null: return

	var origin := _atlasOrigin()
	var size := Vector2(_tileSize()) * _zoom
	var columns := _columns()
	var rows := _rows()
	#a checkerboard under the transparent pixels
	_atlasView.draw_rect(Rect2(origin, Vector2(_atlas.get_size()) * _zoom), Color(0.16, 0.17, 0.2))
	_atlasView.draw_texture_rect(_atlas, Rect2(origin, Vector2(_atlas.get_size()) * _zoom), false)
	var line := Color(1, 1, 1, 0.18)

	for x in columns + 1:
		_atlasView.draw_line(origin + Vector2(x * size.x, 0), origin + Vector2(x * size.x, rows * size.y), line)

	for y in rows + 1:
		_atlasView.draw_line(origin + Vector2(0, y * size.y), origin + Vector2(columns * size.x, y * size.y), line)

	var node := layer()

	if _tabs.current_tab == 1:
		for y in rows:
			for x in columns:
				var kind := Document.tileCollision(node, y * columns + x)
				var box := Rect2(origin + Vector2(x, y) * size, size)

				if kind == 1:
					_atlasView.draw_rect(box.grow(-1), Color(0.3, 0.6, 1.0, 0.45))
					_atlasView.draw_rect(box.grow(-1), Color(0.5, 0.75, 1.0), false, 1.5)
				elif kind == 2:
					_atlasView.draw_rect(Rect2(box.position + Vector2(1, 1), Vector2(box.size.x - 2, maxf(3.0, box.size.y * 0.2))), Color(1.0, 0.6, 0.2, 0.8))
		return

	var picked := Rect2(origin + Vector2(selection.position) * size, Vector2(selection.size) * size)
	_atlasView.draw_rect(picked, Color(Style.ACCENT, 0.25))
	_atlasView.draw_rect(picked, Style.ACCENT, false, 2.0)


func _atlasInput(event: InputEvent):
	if _atlas == null or read_only: return

	if event is InputEventMouseButton and event.ctrl_pressed and event.button_index in [MOUSE_BUTTON_WHEEL_UP, MOUSE_BUTTON_WHEEL_DOWN]:
		if event.pressed: _setZoom(_zoom * (2.0 if event.button_index == MOUSE_BUTTON_WHEEL_UP else 0.5))

		_atlasView.accept_event()
		return

	var columns := _columns()
	var rows := _rows()

	if event is InputEventMouseButton and event.button_index == MOUSE_BUTTON_LEFT:
		var tile := _tileAt(event.position)

		if not event.pressed:
			if _atlasDrag.get("collision", false): _finishCollision()

			_atlasDrag = {}
			return

		if tile.x < 0 or tile.y < 0 or tile.x >= columns or tile.y >= rows: return

		if _tabs.current_tab == 1:
			_atlasDrag = {"collision": true, "key": "tileset:%d:%d" % [layerId, Time.get_ticks_msec()]}
			_setCollision(tile, false)
		else:
			_atlasDrag = {"start": tile}
			selection = Rect2i(tile, Vector2i.ONE)

			if tool in [Tool.ERASER, Tool.PICKER]: setTool(Tool.PAINT)

			_changed()

		_atlasView.accept_event()
	elif event is InputEventMouseMotion and not _atlasDrag.is_empty():
		var tile := _tileAt(event.position)
		tile = Vector2i(clampi(tile.x, 0, columns - 1), clampi(tile.y, 0, rows - 1))

		if _atlasDrag.get("collision", false):
			_setCollision(tile, false)
		else:
			var start: Vector2i = _atlasDrag.start
			selection = Rect2i(Vector2i(mini(start.x, tile.x), mini(start.y, tile.y)), (start - tile).abs() + Vector2i.ONE)
			_changed()


func _setCollision(tile: Vector2i, final: bool):
	var index := tile.y * _columns() + tile.x

	if Document.tileCollision(layer(), index) == collisionBrush and not final: return

	var kind := collisionBrush
	apply.call(_atlasDrag.key, final, func(node):
		node.tile_collision = Document.withTileCollision(node, index, kind))
	_atlasView.queue_redraw()


func _finishCollision():
	apply.call(_atlasDrag.key, true, func(_node): pass)


# --- painting in the 2D view ---------------------------------------------------------------------------------------

# The layer's transform on the canvas.
func _layerTransform() -> Transform2D:
	return Document.canvas_transform(sceneRoot.call(), layerId)


func _cellAt(view: Object, at: Vector2) -> Vector2i:
	var local: Vector2 = _layerTransform().affine_inverse() * view.areaToCanvas(at)
	var size := Vector2(_tileSize())
	return Vector2i(floori(local.x / size.x), floori(local.y / size.y))


# The selected pattern as {offset: cell}, turned and flipped as a whole like Godot's.
func pattern() -> Dictionary:
	var out := {}
	var columns := _columns()

	if columns <= 0: return out

	var size := Vector2i(selection.size.y, selection.size.x) if transpose else selection.size
	var flags := (Document.TILE_FLIP_H if flip_h else 0) | (Document.TILE_FLIP_V if flip_v else 0) | (Document.TILE_TRANSPOSE if transpose else 0)

	for y in selection.size.y:
		for x in selection.size.x:
			var tile := selection.position + Vector2i(x, y)
			var at := Vector2i(y, x) if transpose else Vector2i(x, y)

			if flip_h: at.x = size.x - 1 - at.x

			if flip_v: at.y = size.y - 1 - at.y

			out[at] = (tile.y * columns + tile.x) | flags

	return out


func _patternSize() -> Vector2i:
	return Vector2i(selection.size.y, selection.size.x) if transpose else selection.size


# Cells a tool would change from `start` to `end`: {cell: value, or -1 to erase}.
func _toolCells(start: Vector2i, end: Vector2i, erase: bool) -> Dictionary:
	var out := {}
	var stamp := pattern()
	var size := _patternSize()

	match tool:
		Tool.LINE:
			for cell in _line(start, end):
				_stamp(out, start, cell, stamp, size, erase)
		Tool.RECT:
			var low := Vector2i(mini(start.x, end.x), mini(start.y, end.y))
			var high := Vector2i(maxi(start.x, end.x), maxi(start.y, end.y))

			for y in range(low.y, high.y + 1):
				for x in range(low.x, high.x + 1):
					var at := Vector2i(x, y)
					out[at] = -1 if erase else stamp.get(Vector2i(posmod(x - start.x, size.x), posmod(y - start.y, size.y)), -1)
		_:
			_stamp(out, start, end, stamp, size, erase)

	return out


# The pattern placed on the grid it makes from `origin`, where it covers `cell` (Eraser: that cell only).
func _stamp(out: Dictionary, origin: Vector2i, cell: Vector2i, stamp: Dictionary, size: Vector2i, erase: bool):
	if erase or tool == Tool.ERASER:
		out[cell] = -1
		return

	var corner := origin + Vector2i(floori(float(cell.x - origin.x) / size.x) * size.x, floori(float(cell.y - origin.y) / size.y) * size.y)

	for offset in stamp: out[corner + offset] = stamp[offset]


static func _line(a: Vector2i, b: Vector2i) -> Array:
	var out := []
	var d := (b - a).abs()
	var step := Vector2i(1 if b.x >= a.x else -1, 1 if b.y >= a.y else -1)
	var error := d.x - d.y
	var at := a

	while true:
		out.append(at)

		if at == b: break

		var e2 := 2 * error

		if e2 > -d.y:
			error -= d.y
			at.x += step.x

		if e2 < d.x:
			error += d.x
			at.y += step.y

	return out


# Bucket: the cells with the clicked cell's value, connected to it unless Contiguous is off.
func _fillCells(start: Vector2i, erase: bool) -> Dictionary:
	var out := {}
	var target: int = _cells.get(start, -1)
	var stamp := pattern()
	var size := _patternSize()
	var value := func(cell: Vector2i): return -1 if erase else int(stamp.get(Vector2i(posmod(cell.x - start.x, size.x), posmod(cell.y - start.y, size.y)), -1))

	if not contiguous:
		if target < 0: return {start: value.call(start)}

		for cell in _cells:
			if _cells[cell] == target: out[cell] = value.call(cell)

		return out

	#an empty region is bounded by the cells in use (or is just the clicked cell on an empty layer)
	var bounds := Rect2i(start, Vector2i.ZERO)

	for cell in _cells: bounds = bounds.expand(cell)

	bounds.size += Vector2i.ONE
	var stack := [start]
	var seen := {start: true}

	while not stack.is_empty() and out.size() < MAX_FILL:
		var cell: Vector2i = stack.pop_back()
		out[cell] = value.call(cell)

		for d in [Vector2i.RIGHT, Vector2i.LEFT, Vector2i.DOWN, Vector2i.UP]:
			var next: Vector2i = cell + d

			if seen.has(next) or not bounds.has_point(next) or int(_cells.get(next, -1)) != target: continue

			seen[next] = true
			stack.append(next)

	return out


# Input in the 2D view while painting; true when it was used.
func viewportInput(view: Object, event: InputEvent) -> bool:
	if not painting(): return false

	if event is InputEventKey and event.pressed and not event.echo and not event.ctrl_pressed and not event.alt_pressed:
		var index := TOOL_KEYS.find(event.keycode)

		if index >= 0:
			setTool(index)
			return true

		match event.keycode:
			KEY_C: _flipH.button_pressed = not _flipH.button_pressed
			KEY_V: _flipV.button_pressed = not _flipV.button_pressed
			KEY_X: _transpose.button_pressed = not _transpose.button_pressed
			KEY_Z: _rotate(event.shift_pressed)
			_: return false

		return true

	if event is InputEventMouseButton and event.button_index in [MOUSE_BUTTON_LEFT, MOUSE_BUTTON_RIGHT] and not event.alt_pressed:
		var cell := _cellAt(view, event.position)

		if event.pressed:
			if _stroking(): return true

			if _atlas == null:
				view.status_message.emit("The TileMapLayer has no Tile Set image: set one in the Inspector.")
				return true

			_beginStroke(cell, event.button_index == MOUSE_BUTTON_RIGHT, event.shift_pressed)
		elif _stroking() and event.button_index == _stroke.button:
			_endStroke(cell)

		return true

	if event is InputEventMouseMotion:
		var cell := _cellAt(view, event.position)
		var moved := cell != _hover or not _hovering
		_hover = cell
		_hovering = true

		if _stroking() and cell != _stroke.last: _continueStroke(cell)
		elif moved: cells_changed.emit()

		#hovering paints nothing; the view still pans with the middle button
		return _stroking()

	return false


func _stroking() -> bool:
	return _stroke.has("button")


func viewportExited():
	_hovering = false
	cells_changed.emit()


# Godot's Rotate Left/Right of the pattern: a quarter turn is a transpose plus a flip.
func _rotate(left: bool):
	#the turns in order: none, right (transpose + flip H), half (flip H + V), left (transpose + flip V)
	var states := [[false, false, false], [true, false, true], [true, true, false], [false, true, true]]
	var current := states.find([flip_h, flip_v, transpose])
	var next: Array = states[posmod((current if current >= 0 else 0) + (-1 if left else 1), 4)]
	_flipH.set_pressed_no_signal(next[0])
	_flipV.set_pressed_no_signal(next[1])
	_transpose.set_pressed_no_signal(next[2])
	flip_h = next[0]
	flip_v = next[1]
	transpose = next[2]
	_changed()


func _beginStroke(cell: Vector2i, erase: bool, shift: bool):
	_strokes += 1
	var start := cell

	#Shift+click: a line from the last painted cell, as Godot does
	if shift and tool == Tool.PAINT and _stroke.has("lastPainted"): start = _stroke.lastPainted

	_stroke = {"button": MOUSE_BUTTON_RIGHT if erase else MOUSE_BUTTON_LEFT, "start": start, "last": cell, "erase": erase,
		"key": "tiles:%d:%d" % [layerId, _strokes], "preview": {}}

	match tool:
		Tool.PICKER:
			_pick(cell, cell)
		Tool.BUCKET:
			_write(_fillCells(cell, erase), true)
			_stroke = {}
		Tool.LINE, Tool.RECT:
			_stroke.preview = _toolCells(start, cell, erase)
			cells_changed.emit()
		_:
			if start != cell:
				var saved := tool
				tool = Tool.LINE
				_write(_toolCells(start, cell, erase), false)
				tool = saved
			else:
				_write(_toolCells(start, cell, erase), false)


func _continueStroke(cell: Vector2i):
	var last: Vector2i = _stroke.last
	_stroke.last = cell

	match tool:
		Tool.PICKER:
			_pick(_stroke.start, cell)
		Tool.LINE, Tool.RECT:
			_stroke.preview = _toolCells(_stroke.start, cell, _stroke.erase)
			cells_changed.emit()
		_:
			#every cell between, so a fast drag leaves no gaps
			var changed := {}

			for at in _line(last, cell):
				changed.merge(_toolCells(_stroke.start, at, _stroke.erase), true)

			_write(changed, false)


func _endStroke(cell: Vector2i):
	if tool in [Tool.LINE, Tool.RECT]:
		_write(_toolCells(_stroke.start, cell, _stroke.erase), true)
	elif tool != Tool.PICKER:
		_write({}, true)

	_stroke = {"lastPainted": cell}


# The Picker: the layer's tiles under a rectangle of cells become the selection (one tile, or a pattern of a uniform
# tile set rectangle), with their flips.
func _pick(a: Vector2i, b: Vector2i):
	var value: int = _cells.get(a, -1)
	var columns := _columns()

	if value < 0 or columns <= 0: return

	var tile := value & Document.TILE_INDEX
	var corner := Vector2i(tile % columns, tile / columns)
	var size := (b - a).abs() + Vector2i.ONE
	size = Vector2i(mini(size.x, columns - corner.x), mini(size.y, _rows() - corner.y))
	selection = Rect2i(corner, Vector2i.ONE if a == b else size)
	_flipH.set_pressed_no_signal(value & Document.TILE_FLIP_H != 0)
	_flipV.set_pressed_no_signal(value & Document.TILE_FLIP_V != 0)
	_transpose.set_pressed_no_signal(value & Document.TILE_TRANSPOSE != 0)
	flip_h = _flipH.button_pressed
	flip_v = _flipV.button_pressed
	transpose = _transpose.button_pressed
	_changed()


# Writes cells (value -1 erases) as one undoable step per stroke.
func _write(changes: Dictionary, final: bool):
	if changes.is_empty() and not final: return

	for cell in changes:
		if cell.x < -32768 or cell.y < -32768 or cell.x > 32767 or cell.y > 32767: continue

		if int(changes[cell]) < 0: _cells.erase(cell)
		else: _cells[cell] = int(changes[cell])

	var text := Document.encodeTiles(_cells)
	_cellsText = text
	apply.call(_stroke.get("key", "tiles:%d" % layerId), final, func(node): node.tile_map_data = text)
	_changed()


# --- what the 2D view draws --------------------------------------------------------------------------------------

# Called by the 2D view with its overlay: the layer's grid near the cursor, its used rectangle and the tiles a tool
# would paint, in the layer's own space.
func drawOverlay(view: Object, canvas: Control):
	if not painting(): return

	var t: Transform2D = view.canvasToAreaTransform() * _layerTransform()
	#the view draws in its area's coordinates
	var base := Transform2D(0.0, Vector2.ONE, 0.0, -canvas.position)
	canvas.draw_set_transform_matrix(base * t)
	var size := Vector2(_tileSize())
	var pixel := 1.0 / maxf(t.get_scale().x, 0.0001)

	if not _cells.is_empty():
		var used := Rect2i(_cells.keys()[0], Vector2i.ZERO)

		for cell in _cells: used = used.expand(cell)

		used.size += Vector2i.ONE
		canvas.draw_rect(Rect2(Vector2(used.position) * size, Vector2(used.size) * size), Color(1.0, 0.7, 0.35, 0.6), false, pixel)

	if not _hovering and not _stroking():
		canvas.draw_set_transform_matrix(base)
		return

	#a few cells of grid around the cursor, fading out, as Godot's TileMap editor shows it
	var radius := 6

	for i in range(-radius, radius + 2):
		var fade := 0.22 * (1.0 - absf(i - 0.5) / (radius + 1))
		var x := (_hover.x + i) * size.x
		var y := (_hover.y + i) * size.y
		canvas.draw_line(Vector2(x, (_hover.y - radius) * size.y), Vector2(x, (_hover.y + radius + 1) * size.y), Color(1, 1, 1, fade), pixel)
		canvas.draw_line(Vector2((_hover.x - radius) * size.x, y), Vector2((_hover.x + radius + 1) * size.x, y), Color(1, 1, 1, fade), pixel)

	var preview: Dictionary = _stroke.get("preview", {})

	if preview.is_empty() and not _stroking():
		preview = _fillCells(_hover, false) if tool == Tool.BUCKET else _toolCells(_hover, _hover, false)

	for cell in preview:
		var box := Rect2(Vector2(cell) * size, size)
		var value := int(preview[cell])

		if value < 0 or tool == Tool.PICKER:
			canvas.draw_rect(box, Color(1.0, 0.3, 0.3, 0.35) if value < 0 else Color(1, 1, 1, 0.2))
			canvas.draw_rect(box, Color(1.0, 0.4, 0.4, 0.8) if value < 0 else Color(1, 1, 1, 0.6), false, pixel)
		else:
			_drawTile(canvas, box, value, Color(1, 1, 1, 0.6))
			canvas.draw_rect(box, Color(1, 1, 1, 0.35), false, pixel)

	canvas.draw_set_transform_matrix(base)


# A tile as the runtime draws it: flips mirror the cell, transpose swaps the image's axes (Godot's draw_tile).
func _drawTile(canvas: Control, box: Rect2, value: int, modulate: Color):
	var columns := _columns()

	if _atlas == null or columns <= 0: return

	var size := Vector2(_tileSize())
	var tile := value & Document.TILE_INDEX
	var source := Rect2(Vector2(tile % columns, tile / columns) * size, size)
	var dest := box

	if value & Document.TILE_FLIP_H:
		dest.position.x += dest.size.x
		dest.size.x = -dest.size.x

	if value & Document.TILE_FLIP_V:
		dest.position.y += dest.size.y
		dest.size.y = -dest.size.y

	canvas.draw_texture_rect_region(_atlas, dest, source, modulate, value & Document.TILE_TRANSPOSE != 0)
