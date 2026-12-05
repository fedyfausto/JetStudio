extends VBoxContainer
# The TileMapLayer's tiles in the Inspector, like Godot's TileMap panel: the atlas cut into tile_size tiles, the selected
# one highlighted. While Paint is on, the 2D view paints that tile with the left button and erases with the right one.
# In Collision mode a click on a tile cycles its shape: none, solid (red), one-way (a bar on its top edge).

signal edited(key: String, value: Variant, final: bool)

const NONE := 0
const SOLID := 1
const ONE_WAY := 2
const SHAPE_NAMES := ["no collision", "solid", "one-way"]
const COLLISION_COLOR := Color(1.0, 0.35, 0.3)

const Style := preload("res://scripts/theme.gd")
const Icons := preload("res://scripts/icons.gd")

# Shared with the 2D view (viewport_3d.gd): the atlas index painted, and whether painting is on.
static var selected := 0
static var painting := true
# clicks in the atlas set collision shapes instead of choosing the tile to paint
static var collisionMode := false
# absolute path -> {mtime, texture}
static var _atlases := {}

# res:// -> absolute path
var resolvePath: Callable
# res:// -> the texture's size after its import settings (what the runtime cuts into tiles)
var importedSize: Callable
var read_only := false
var _node: Dictionary = {}
var _texture: Texture2D
var _tileSize := Vector2i(16, 16)
var _view: Control
var _info: Label
var _paint: Button
var _collision: Button
var _clear: Button


func _ready():
	add_theme_constant_override("separation", 4)
	size_flags_horizontal = Control.SIZE_EXPAND_FILL
	var bar := HBoxContainer.new()
	bar.add_theme_constant_override("separation", 4)
	add_child(bar)
	_paint = Button.new()
	_paint.toggle_mode = true
	_paint.text = "Paint"
	_paint.icon = Icons.get_icon("Edit")
	_paint.tooltip_text = "Paint in the 2D view: left button paints the selected tile, right button erases.\nOff: the 2D view selects and moves nodes as usual."
	_paint.button_pressed = painting
	_paint.toggled.connect(func(on): painting = on)
	bar.add_child(_paint)
	_collision = Button.new()
	_collision.toggle_mode = true
	_collision.text = "Collision"
	_collision.icon = Icons.get_icon("CollisionShape2D")
	_collision.tooltip_text = "Click tiles of the atlas to cycle their collision: none, solid (red), one-way (bar on top).\nOne-way tiles stop bodies only from above."
	_collision.button_pressed = collisionMode
	_collision.toggled.connect(func(on):
		collisionMode = on
		_updateInfo()
		_view.queue_redraw())
	bar.add_child(_collision)
	_info = Label.new()
	_info.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	_info.clip_text = true
	_info.add_theme_color_override("font_color", Style.MUTED)
	_info.add_theme_font_size_override("font_size", 12)
	bar.add_child(_info)
	_clear = Button.new()
	_clear.theme_type_variation = "FlatButton"
	_clear.icon = Icons.get_icon("Clear")
	_clear.tooltip_text = "Erase every cell of the layer"
	_clear.pressed.connect(func(): edited.emit("cells", [], true))
	bar.add_child(_clear)
	_view = Control.new()
	_view.custom_minimum_size = Vector2(0, 64)
	_view.mouse_default_cursor_shape = Control.CURSOR_POINTING_HAND
	_view.draw.connect(_drawAtlas)
	_view.gui_input.connect(_atlasInput)
	_view.resized.connect(_fit)
	add_child(_view)


func setNode(target: Dictionary):
	_node = target
	var size: Array = target.get("tile_size", [16.0, 16.0])
	_tileSize = Vector2i(maxi(1, int(size[0])), maxi(1, int(size[1])))
	_texture = _load(str(target.get("texture", "")))
	_paint.disabled = read_only
	_collision.disabled = read_only
	_clear.disabled = read_only or (target.get("cells", []) as Array).is_empty()
	var count := tileCount()

	if count > 0: selected = clampi(selected, 0, count - 1)

	_updateInfo()
	_fit()
	_view.queue_redraw()


func columns() -> int:
	return _texture.get_width() / _tileSize.x if _texture != null else 0


func tileCount() -> int:
	return columns() * (_texture.get_height() / _tileSize.y) if _texture != null else 0


func _load(path: String) -> Texture2D:
	if path.is_empty() or not resolvePath.is_valid(): return null

	var file: String = resolvePath.call(path)

	if not FileAccess.file_exists(file): return null

	var mtime := FileAccess.get_modified_time(file)
	var size: Vector2i = importedSize.call(path) if importedSize.is_valid() else Vector2i.ZERO
	var cached: Dictionary = _atlases.get(file, {})

	if cached.get("mtime", -1) == mtime and cached.get("size") == size: return cached.texture

	var image := Image.load_from_file(file)

	if image == null or image.is_empty(): return null

	#the import may shrink it (Max Size): tiles are cut from that size, as in the runtime
	if size.x > 0 and size.y > 0 and size != image.get_size(): image.resize(size.x, size.y, Image.INTERPOLATE_NEAREST)

	cached = {"mtime": mtime, "size": size, "texture": ImageTexture.create_from_image(image)}
	_atlases[file] = cached
	return cached.texture


func _updateInfo():
	var cells: Array = _node.get("cells", [])

	if _texture == null:
		_info.text = "Set a Texture: the tile atlas."
	elif tileCount() == 0:
		_info.text = "The texture is smaller than one tile."
	elif collisionMode:
		var shapes: Array = _node.get("tile_collision", [])
		var solid := shapes.count(SOLID)
		var oneWay := shapes.count(ONE_WAY)
		_info.text = "Click tiles: %d solid, %d one-way" % [solid, oneWay]
	else:
		var c := columns()
		_info.text = "Tile %d (%d, %d) · %d cells" % [selected, selected % c, selected / c, cells.size() / 3]


# The atlas scaled by whole steps (pixel art stays sharp) to the Inspector's width.
func _scale() -> float:
	if _texture == null: return 1.0

	#not laid out yet: 1:1
	if _view.size.x <= 2.0: return 1.0

	var fit := (_view.size.x - 2.0) / _texture.get_width()
	return floorf(fit) if fit >= 1.0 else fit


func _fit():
	if _view == null: return

	var height := 64.0 if _texture == null else _texture.get_height() * _scale() + 2.0
	if not is_equal_approx(_view.custom_minimum_size.y, height): _view.custom_minimum_size.y = height
	_view.queue_redraw()


func _drawAtlas():
	_view.draw_rect(Rect2(Vector2.ZERO, _view.size), Color(0, 0, 0, 0.25))

	if _texture == null: return

	var s := _scale()
	var origin := Vector2(1, 1)
	var size := Vector2(_texture.get_size()) * s
	_view.draw_texture_rect(_texture, Rect2(origin, size), false)
	var c := columns()
	var rows := _texture.get_height() / _tileSize.y
	var grid := Color(1, 1, 1, 0.18)

	for x in c + 1: _view.draw_line(origin + Vector2(x * _tileSize.x * s, 0), origin + Vector2(x * _tileSize.x * s, rows * _tileSize.y * s), grid)

	for y in rows + 1: _view.draw_line(origin + Vector2(0, y * _tileSize.y * s), origin + Vector2(c * _tileSize.x * s, y * _tileSize.y * s), grid)

	#collision shapes: solid tiles tinted, one-way tiles with a bar on their top edge (faint while painting)
	var shapes: Array = _node.get("tile_collision", [])
	var strength := 1.0 if collisionMode else 0.45

	for tile in mini(shapes.size(), tileCount()):
		var kind := int(shapes[tile])

		if kind == NONE: continue

		var box := Rect2(origin + Vector2((tile % c) * _tileSize.x, (tile / c) * _tileSize.y) * s, Vector2(_tileSize) * s)

		if kind == SOLID:
			_view.draw_rect(box, Color(COLLISION_COLOR, 0.3 * strength))
			_view.draw_rect(box.grow(-1), Color(COLLISION_COLOR, 0.9 * strength), false, 1.0)
		else:
			_view.draw_rect(Rect2(box.position, Vector2(box.size.x, maxf(2.0, box.size.y * 0.15))), Color(COLLISION_COLOR, 0.9 * strength))

	if c > 0 and tileCount() > 0 and not collisionMode:
		var cell := Rect2(origin + Vector2((selected % c) * _tileSize.x, (selected / c) * _tileSize.y) * s, Vector2(_tileSize) * s)
		_view.draw_rect(cell, Style.ACCENT, false, 2.0)


func _atlasInput(event: InputEvent):
	if read_only or _texture == null or tileCount() == 0: return

	if event is InputEventMouseButton and event.pressed and event.button_index == MOUSE_BUTTON_LEFT:
		var at: Vector2 = (event.position - Vector2(1, 1)) / _scale()
		var x := int(at.x) / _tileSize.x
		var y := int(at.y) / _tileSize.y

		if at.x < 0 or at.y < 0 or x >= columns() or y >= _texture.get_height() / _tileSize.y: return

		var tile := y * columns() + x

		if collisionMode:
			#none -> solid -> one-way -> none; the list ends at the last tile with a shape
			var shapes: Array = (_node.get("tile_collision", []) as Array).duplicate()

			while shapes.size() <= tile: shapes.append(NONE)

			shapes[tile] = (int(shapes[tile]) + 1) % 3

			while not shapes.is_empty() and int(shapes.back()) == NONE: shapes.pop_back()

			edited.emit("tile_collision", shapes, true)
			_view.accept_event()
			return

		selected = tile
		painting = true
		_paint.set_pressed_no_signal(true)
		_updateInfo()
		_view.queue_redraw()
		_view.accept_event()
