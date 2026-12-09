extends VBoxContainer

signal camera_changed
signal node_picked(id: int)
signal transform_edited(id: int, local: Transform3D, final: bool)
signal delete_requested
signal duplicate_requested
signal file_dropped(id: int, path: String)
signal model_dropped(path: String, position: Vector3)
signal control_moved(id: int, position: Vector2, final: bool)
# 2D view gizmos: position, rotation_degrees, scale, size...
signal canvas_edited(id: int, values: Dictionary, final: bool)
signal status_message(text: String)

const Document := preload("res://scripts/scene_document.gd")
const Style := preload("res://scripts/theme.gd")
const Icons := preload("res://scripts/icons.gd")
# Game resolution from the project hardware, see set_resolution().
var W := 320.0
var H := 240.0
const NEAR := 0.05
# radians per pixel (Godot: 0.25 degrees)
const ORBIT_SPEED := 0.0044
const GIZMO_PIXELS := 80.0
const GIZMO_2D := 60.0
const RING_2D := 54.0

enum Tool { SELECT, MOVE, ROTATE, SCALE }
enum Nav { NONE, ORBIT, PAN, ZOOM, FREELOOK, GIZMO, MOVE_2D, EDIT_2D }

var bridge: Object
# Callable(node) -> [min, max] local bounds of an imported mesh part (empty if unknown).
var meshBounds: Callable
# Callable(node) -> Rect2 of a 2D Control in Jet screen pixels.
var controlRect: Callable
# Callable(resPath) -> Vector2i: a texture's size after import.
var textureSize: Callable
# The TileMap panel: while it paints, the 2D view's clicks paint the selected TileMapLayer (tilemap_panel.gd).
var tileEditor: Object
var root: Dictionary = {}
var selected := 0
var playing := false
var tool := Tool.MOVE
var localSpace := false
var snap := false
var show_grid := true
# Display Wireframe: Jet has none, the runtime draws the edges
var show_wireframe := false
var previewCamera := false

# Editor camera ("cursor" like Godot's): orbit pivot, distance and angles.
var pivot := Vector3(0, 0.5, 0)
var distance := 7.0
var yaw := deg_to_rad(35.0)
var pitch := deg_to_rad(-28.0)
var fov := 70.0
var flySpeed := 4.0

var viewOrigin := Vector3.ZERO
var viewBasis := Basis.IDENTITY
var viewFov := 70.0

# 2D view, Godot's 2D editor: the canvas point at the image's top-left corner, and the zoom.
var mode_2d := false
var canvas_zoom := 0.8
var canvas_origin := Vector2(-40, -30)
# toolbar buttons only the 3D view has
var _tools3D := []

var area: Control
var image: TextureRect
var overlay: Control
var stats: Label
var _toolButtons := []
var _localButton: Button
var _snapButton: Button
var _previewButton: Button
var _viewMenu: MenuButton
var _transformMenu: MenuButton
var _badge: Label
var _nav := Nav.NONE
var _press := Vector2.ZERO
var _leftDown := false
var _hoverAxis := -1
# Godot's navigation gizmo: the axis circle under the cursor (0..5 = +X, -X, +Y, -Y, +Z, -Z) and a drag that started on it
var _hoverNav := -1
var _navDrag := false
var _drag := {}
# [{id, position}]
var _gizmoIcons := []
var _hover2D := {}


func _ready():
	add_theme_constant_override("separation", 2)
	var bar := HBoxContainer.new()
	bar.add_theme_constant_override("separation", 2)
	add_child(bar)
	var tools := [["ToolSelect", "Select Mode (Q)"], ["ToolMove", "Move Mode (W)"],
		["ToolRotate", "Rotate Mode (E)"], ["ToolScale", "Scale Mode (R)"]]
	var group := ButtonGroup.new()

	for i in tools.size():
		var button := _barButton(tools[i][0], tools[i][1], true)
		button.button_group = group
		button.button_pressed = i == tool
		var index := i
		button.pressed.connect(func(): _setTool(index))
		bar.add_child(button)
		_toolButtons.append(button)

	bar.add_child(VSeparator.new())
	_localButton = _barButton("Object", "Use Local Space (T)", true)
	_localButton.toggled.connect(func(on): localSpace = on; overlay.queue_redraw())
	bar.add_child(_localButton)
	_snapButton = _barButton("Snap", "Snap: 0.5 m · 15° · 10% (Y, or hold Ctrl)", true)
	_snapButton.toggled.connect(func(on): snap = on)
	bar.add_child(_snapButton)
	bar.add_child(VSeparator.new())
	#Godot's Transform menu of the 3D view
	_transformMenu = MenuButton.new()
	_transformMenu.text = "Transform"
	_transformMenu.tooltip_text = "Transform the selection"
	_transformMenu.get_popup().add_item("Snap Object to Floor  (PgDown)", 0)
	_transformMenu.get_popup().id_pressed.connect(func(_id): snapToFloor())
	bar.add_child(_transformMenu)
	_tools3D.append(_transformMenu)
	_viewMenu = MenuButton.new()
	_viewMenu.text = "View"
	_viewMenu.tooltip_text = "Preset views and view options"
	_viewMenu.get_popup().id_pressed.connect(_onViewMenu)
	_fillViewMenu()
	bar.add_child(_viewMenu)
	_previewButton = _barButton("Camera3D", "Preview: look through the selected Camera3D", true)
	_previewButton.text = "Preview"
	_previewButton.visible = false
	_previewButton.toggled.connect(func(on):
		previewCamera = on
		_updateView())
	bar.add_child(_previewButton)
	_tools3D.append(_localButton)
	var spacer := Control.new()
	spacer.size_flags_horizontal = Control.SIZE_EXPAND_FILL
	bar.add_child(spacer)
	stats = Label.new()
	stats.add_theme_color_override("font_color", Style.MUTED)
	stats.add_theme_font_size_override("font_size", 12)
	bar.add_child(stats)
	var frame := PanelContainer.new()
	frame.theme_type_variation = "ViewportFrame"
	frame.size_flags_vertical = Control.SIZE_EXPAND_FILL
	add_child(frame)
	area = Control.new()
	area.clip_contents = true
	area.focus_mode = Control.FOCUS_CLICK
	area.mouse_filter = Control.MOUSE_FILTER_STOP
	area.gui_input.connect(_input_event)
	area.set_drag_forwarding(Callable(), _canDropFile, _dropFile)
	area.resized.connect(_layout)
	area.mouse_exited.connect(func():
		_hoverAxis = -1
		_hover2D = {}
		if tileEditor != null: tileEditor.viewportExited()
		overlay.queue_redraw())
	frame.add_child(area)
	var background := ColorRect.new()
	background.color = Style.VIEWPORT
	background.set_anchors_and_offsets_preset(Control.PRESET_FULL_RECT)
	background.mouse_filter = Control.MOUSE_FILTER_IGNORE
	area.add_child(background)
	image = TextureRect.new()
	image.expand_mode = TextureRect.EXPAND_IGNORE_SIZE
	image.stretch_mode = TextureRect.STRETCH_SCALE
	image.texture_filter = CanvasItem.TEXTURE_FILTER_NEAREST
	image.mouse_filter = Control.MOUSE_FILTER_IGNORE
	area.add_child(image)
	overlay = Control.new()
	overlay.clip_contents = true
	overlay.mouse_filter = Control.MOUSE_FILTER_IGNORE
	overlay.draw.connect(func():
		_drawOverlay()
		_drawNavGizmo())
	area.add_child(overlay)
	_badge = Label.new()
	_badge.position = Vector2(12, 9)
	_badge.add_theme_font_override("font", Style.bold_font)
	_badge.add_theme_font_size_override("font_size", 11)
	_badge.mouse_filter = Control.MOUSE_FILTER_IGNORE
	area.add_child(_badge)
	_updateView()


func _fillViewMenu():
	var popup := _viewMenu.get_popup()
	popup.clear()

	if not mode_2d:
		popup.add_item("Top View (Kp 7)", 0)
		popup.add_item("Bottom View (Ctrl+Kp 7)", 1)
		popup.add_item("Front View (Kp 1)", 2)
		popup.add_item("Rear View (Ctrl+Kp 1)", 3)
		popup.add_item("Right View (Kp 3)", 4)
		popup.add_item("Left View (Ctrl+Kp 3)", 5)
		popup.add_separator()

	popup.add_item("Center Selection (F)" if mode_2d else "Focus Selection (F)", 6)
	popup.add_item("Reset View", 7)

	if mode_2d: popup.add_item("Zoom 100%", 9)

	popup.add_separator()
	popup.add_check_item("Show Grid", 8)
	popup.set_item_checked(popup.get_item_index(8), show_grid)

	if not mode_2d:
		popup.add_check_item("Display Wireframe", 10)
		popup.set_item_checked(popup.get_item_index(10), show_wireframe)


func setWireframe(on: bool):
	show_wireframe = on

	if bridge != null: bridge.set_wireframe(on)

	_fillViewMenu()
	camera_changed.emit()


# The 2D view (Godot's 2D editor) or the 3D one; the editor renders the canvas only while it is 2D.
func setMode2D(on: bool):
	if on == mode_2d: return

	mode_2d = on
	_nav = Nav.NONE
	_drag = {}
	_hoverAxis = -1
	_hover2D = {}
	area.mouse_default_cursor_shape = Control.CURSOR_ARROW

	for button in _tools3D: button.visible = not on

	_toolButtons[Tool.SCALE].tooltip_text = "Scale Mode (S)" if on else "Scale Mode (R)"
	_snapButton.tooltip_text = "Snap: 8 px · 15° · 10% (Y, or hold Ctrl)" if on else "Snap: 0.5 m · 15° · 10% (Y, or hold Ctrl)"

	if on and previewCamera: _previewButton.button_pressed = false

	_fillViewMenu()
	setScene(root, selected, playing)
	camera_changed.emit()


func canvasToArea(point: Vector2) -> Vector2:
	var rect := _imageRect()
	return rect.position + (point - canvas_origin) * canvas_zoom * (rect.size.x / W)


# canvasToArea() as a transform, for drawing in canvas (or a node's) coordinates.
func canvasToAreaTransform() -> Transform2D:
	var rect := _imageRect()
	var k := canvas_zoom * rect.size.x / W
	return Transform2D(0.0, Vector2(k, k), 0.0, rect.position - canvas_origin * k)


func _tilePainting() -> bool:
	return mode_2d and not playing and tileEditor != null and tileEditor.painting()


func areaToCanvas(point: Vector2) -> Vector2:
	var rect := _imageRect()
	return canvas_origin + (point - rect.position) / (rect.size.x / W) / canvas_zoom


func _zoom2D(factor: float, at: Vector2):
	var anchor := areaToCanvas(at)
	canvas_zoom = clampf(canvas_zoom * factor, 0.05, 32.0)
	canvas_origin = anchor - (at - _imageRect().position) / (_imageRect().size.x / W) / canvas_zoom
	_view2DChanged()


func _pan2D(relative: Vector2):
	canvas_origin -= relative / (_imageRect().size.x / W) / canvas_zoom
	_view2DChanged()


func _center2D(center: Vector2):
	canvas_origin = center - Vector2(W, H) * 0.5 / canvas_zoom
	_view2DChanged()


func _view2DChanged():
	setScene(root, selected, playing)
	camera_changed.emit()


func _barButton(icon: String, tooltip: String, toggle: bool) -> Button:
	var button := Button.new()
	button.theme_type_variation = "FlatButton"
	button.icon = Icons.get_icon(icon)
	button.tooltip_text = tooltip
	button.toggle_mode = toggle
	button.focus_mode = Control.FOCUS_NONE
	return button


func _setTool(index: int):
	tool = index
	_toolButtons[index].button_pressed = true
	overlay.queue_redraw()


func set_resolution(size: Vector2i):
	if Vector2(size) == Vector2(W, H): return

	W = size.x
	H = size.y
	_layout()

	if not root.is_empty(): setScene(root, selected, playing)


func set_frame(texture: Texture2D):
	image.texture = texture
	#outlines and selection come from the runtime's last frame
	overlay.queue_redraw()


func setScene(newRoot: Dictionary, newSelected: int, is_playing: bool):
	root = newRoot
	selected = newSelected
	playing = is_playing
	var node := Document.find(root, selected) if selected > 0 else {}
	var isCamera := not node.is_empty() and str(node.type) == "Camera3D"
	_previewButton.visible = isCamera and not mode_2d

	if not isCamera and previewCamera:
		previewCamera = false
		_previewButton.set_pressed_no_signal(false)
		_updateView()
	elif previewCamera:
		_updateView()

	if playing:
		_badge.text = "▶  GAME RUNNING · editor view"
		_badge.add_theme_color_override("font_color", Style.WARNING)
	elif mode_2d:
		_badge.text = "2D  ·  JET %d×%d  ·  %d%%" % [int(W), int(H), roundi(canvas_zoom * 100)]
		_badge.add_theme_color_override("font_color", Color(Style.MUTED, 0.9))
	elif previewCamera:
		_badge.text = "Camera preview: " + str(node.get("name", ""))
		_badge.add_theme_color_override("font_color", Style.ACCENT)
	else:
		_badge.text = "PERSPECTIVE  ·  JET %d×%d" % [int(W), int(H)]
		_badge.add_theme_color_override("font_color", Color(Style.MUTED, 0.9))

	overlay.queue_redraw()


func _layout():
	var rect := _imageRect()
	image.position = rect.position
	image.size = rect.size
	overlay.position = rect.position
	overlay.size = rect.size
	overlay.queue_redraw()


func _imageRect() -> Rect2:
	var k := minf(area.size.x / W, area.size.y / H)
	var fitted := Vector2(W, H) * k
	return Rect2((area.size - fitted) * 0.5, fitted)

func editorBasis() -> Basis:
	return Basis.from_euler(Vector3(pitch, yaw, 0))


func editorEye() -> Vector3:
	return pivot + editorBasis() * Vector3(0, 0, distance)


func _updateView():
	var node := Document.find(root, selected) if previewCamera and selected > 0 else {}

	if not node.is_empty() and str(node.type) == "Camera3D":
		var t := Document.global_transform(root, selected)
		viewOrigin = t.origin
		viewBasis = t.basis.orthonormalized()
		viewFov = float(node.get("fov", 75.0))
	else:
		viewOrigin = editorEye()
		viewBasis = editorBasis()
		viewFov = fov

	camera_changed.emit()

	if overlay: overlay.queue_redraw()


# Camera rotation for the runtime (YXZ Euler, radians).
func viewRotation() -> Vector3:
	return viewBasis.get_euler()


func saveState() -> Dictionary:
	return {"pivot": [pivot.x, pivot.y, pivot.z], "distance": distance, "yaw": yaw, "pitch": pitch,
		"canvas_zoom": canvas_zoom, "canvas_origin": [canvas_origin.x, canvas_origin.y]}


func loadState(state: Dictionary):
	if state.is_empty(): return

	var p: Array = state.get("pivot", [0, 0.5, 0])
	pivot = Vector3(p[0], p[1], p[2])
	distance = float(state.get("distance", 7.0))
	yaw = float(state.get("yaw", yaw))
	pitch = float(state.get("pitch", pitch))

	if state.has("canvas_zoom"):
		var o: Array = state.get("canvas_origin", [0.0, 0.0])
		canvas_zoom = clampf(float(state.canvas_zoom), 0.05, 32.0)
		canvas_origin = Vector2(float(o[0]), float(o[1]))

	_updateView()


func resetView():
	pivot = Vector3(0, 0.5, 0)
	distance = 7.0
	yaw = deg_to_rad(35.0)
	pitch = deg_to_rad(-28.0)
	#2D: the game's screen in the middle, with a margin around it.
	canvas_zoom = 0.8
	canvas_origin = Vector2(W, H) * 0.5 - Vector2(W, H) * 0.5 / canvas_zoom
	_updateView()

	if mode_2d: _view2DChanged()


func focusSelection():
	if selected <= 0: return

	var node := Document.find(root, selected)

	if node.is_empty(): return

	if mode_2d:
		if Document.isControl(str(node.type)) and controlRect.is_valid(): _center2D((controlRect.call(node) as Rect2).get_center())
		elif Document.is2D(str(node.type)): _center2D(Document.canvas_transform(root, selected).origin)
		return

	if not Document.is3D(str(node.type)): return

	var t := Document.global_transform(root, selected)
	var radius := 1.0

	if str(node.type) in ["MeshInstance3D", "Sprite3D"]:
		var bounds := _boundsOf(node)
		radius = maxf((t.basis * (bounds[1] - bounds[0])).length() * 0.5, 0.3)
		t.origin = t * ((bounds[0] + bounds[1]) * 0.5)

	pivot = t.origin
	distance = clampf(radius * 3.0, 1.0, 200.0)
	_updateView()


func _onViewMenu(id: int):
	match id:
		9:
			canvas_zoom = 1.0
			_center2D(areaToCanvas(_imageRect().get_center()))

		0: _setAngles(0, -PI * 0.5 + 0.0001)
		1: _setAngles(0, PI * 0.5 - 0.0001)
		2: _setAngles(0, 0)
		3: _setAngles(PI, 0)
		4: _setAngles(PI * 0.5, 0)
		5: _setAngles(-PI * 0.5, 0)
		6: focusSelection()
		7: resetView()
		8:
			show_grid = not show_grid
			var popup := _viewMenu.get_popup()
			popup.set_item_checked(popup.get_item_index(8), show_grid)
			overlay.queue_redraw()
		10: setWireframe(not show_wireframe)


func _setAngles(newYaw: float, newPitch: float):
	yaw = newYaw
	pitch = newPitch
	_updateView()


func _process(delta: float):
	if _nav != Nav.FREELOOK: return

	var direction := Vector3.ZERO

	if Input.is_physical_key_pressed(KEY_W): direction.z -= 1

	if Input.is_physical_key_pressed(KEY_S): direction.z += 1

	if Input.is_physical_key_pressed(KEY_A): direction.x -= 1

	if Input.is_physical_key_pressed(KEY_D): direction.x += 1

	if Input.is_physical_key_pressed(KEY_E): direction.y += 1

	if Input.is_physical_key_pressed(KEY_Q): direction.y -= 1

	if direction == Vector3.ZERO: return

	var speed := flySpeed * (3.0 if Input.is_key_pressed(KEY_SHIFT) else 1.0) * (0.25 if Input.is_key_pressed(KEY_ALT) else 1.0)
	var basis := editorBasis()
	var motion := (basis * direction.normalized()) * speed * delta

	if direction.y != 0 and direction.x == 0 and direction.z == 0: motion = Vector3(0, direction.y, 0) * speed * delta

	pivot += motion
	_updateView()

func _pixelsPerUnit() -> float:
	return _imageRect().size.x / W


func _focal() -> float:
	return (H * 0.5) / tan(deg_to_rad(viewFov) * 0.5)


func _toCamera(p: Vector3) -> Vector3:
	var rel := p - viewOrigin
	return Vector3(viewBasis.x.dot(rel), viewBasis.y.dot(rel), viewBasis.z.dot(rel))


# Screen position (area coordinates) of a camera-space point in front of the camera.
func _cameraToScreen(c: Vector3) -> Vector2:
	var depth := -c.z
	var f := _focal()
	var virtual := Vector2(W * 0.5 + c.x * f / depth, H * 0.5 - c.y * f / depth)
	var rect := _imageRect()
	return rect.position + virtual * (rect.size.x / W)


func project(p: Vector3) -> Variant:
	var c := _toCamera(p)

	if -c.z < NEAR: return null

	return _cameraToScreen(c)


func ray(screen: Vector2) -> Array:
	var rect := _imageRect()
	var virtual := (screen - rect.position) / (rect.size.x / W)
	var f := _focal()
	var direction := Vector3((virtual.x - W * 0.5) / f, -(virtual.y - H * 0.5) / f, -1.0)
	return [viewOrigin, (viewBasis * direction).normalized()]


func _worldPerPixel(p: Vector3) -> float:
	var depth := maxf(-_toCamera(p).z, NEAR)
	return depth / (_focal() * _pixelsPerUnit())


func _segment(a: Vector3, b: Vector3, color: Color, width: float = 1.0):
	var ca := _toCamera(a)
	var cb := _toCamera(b)
	var da := -ca.z
	var db := -cb.z

	if da < NEAR and db < NEAR: return

	if da < NEAR: ca = ca.lerp(cb, (NEAR - da) / (db - da))
	elif db < NEAR: cb = cb.lerp(ca, (NEAR - db) / (da - db))
	overlay.draw_line(_cameraToScreen(ca), _cameraToScreen(cb), color, width, true)

func _drawOverlay():
	var rect := _imageRect()
	_gizmoIcons.clear()

	if root.is_empty(): return

	if mode_2d:
		_drawOverlay2D(rect)
		return
	#the overlay is clipped to the Jet image; draw in area coordinates.
	overlay.draw_set_transform(-overlay.position)

	if show_grid and not previewCamera: _drawGrid()

	var nodes := []
	Document.walk(root, func(n, _p, _d): nodes.append(n))

	for node in nodes:
		var type := str(node.type)

		if type == "CollisionShape3D":
			_drawCollision(node, Document.global_transform(root, int(node.id)), int(node.id) == selected)
			continue

		if type == "CollisionShape2D":
			_drawShape2D(node, int(node.id) == selected, rect)
			continue

		if type == "CPUParticles3D" and not playing:
			var t := Document.global_transform(root, int(node.id))
			_drawParticles(node, t, int(node.id) == selected)
			var point = project(t.origin)

			if point != null and rect.has_point(point):
				var icon := Icons.get_icon("CPUParticles3D")

				if icon:
					overlay.draw_texture_rect(icon, Rect2(point - Vector2(10, 10), Vector2(20, 20)), false,
						Color(1, 1, 1, 0.95 if int(node.id) == selected else 0.7))

				_gizmoIcons.append({"id": int(node.id), "position": point})

			continue

		if type == "Camera3D" or type == "DirectionalLight3D":
			var t := Document.global_transform(root, int(node.id))

			if previewCamera and int(node.id) == selected: continue

			var is_selected := int(node.id) == selected

			if type == "Camera3D": _drawCamera(t, float(node.get("fov", 75.0)), is_selected)
			else: _drawLight(t, is_selected)
			var point = project(t.origin)

			if point != null and rect.has_point(point):
				var icon := Icons.get_icon("GizmoCamera3D" if type == "Camera3D" else "GizmoDirectionalLight")

				if icon:
					overlay.draw_texture_rect(icon, Rect2(point - Vector2(12, 12), Vector2(24, 24)), false,
						Color(1, 1, 1, 0.95 if is_selected else 0.7))

				_gizmoIcons.append({"id": int(node.id), "position": point})

	var node := Document.find(root, selected) if selected > 0 else {}

	if not node.is_empty() and Document.isControl(str(node.type)) and controlRect.is_valid():
		_drawControl(controlRect.call(node), rect)
		return

	if not node.is_empty() and Document.is2D(str(node.type)):
		var drawn: Rect2i = bridge.drawn_rect(selected) if bridge != null else Rect2i()

		if drawn.has_area(): _drawControl(Rect2(drawn), rect)

		return

	if node.is_empty() or not Document.is3D(str(node.type)) or previewCamera: return

	var global := Document.global_transform(root, selected)

	if str(node.type) in ["MeshInstance3D", "Sprite3D"]:
		var bounds := _boundsOf(node)
		_drawBox(global, bounds[0], bounds[1], Color("ffb35c"))

	if playing: return

	match tool:
		Tool.MOVE: _drawMove(global)
		Tool.ROTATE: _drawRotate(global)
		Tool.SCALE: _drawScale(global)
		Tool.SELECT: _drawAxesCross(global)


func _boundsOf(node: Dictionary) -> Array:
	var mesh := str(node.get("mesh", "Box"))

	if mesh == "File" or str(node.type) == "Sprite3D":
		var bounds: Array = meshBounds.call(node) if meshBounds.is_valid() else []
		return bounds if not bounds.is_empty() else [Vector3(-0.1, -0.1, -0.1), Vector3(0.1, 0.1, 0.1)]

	return Document.MESH_BOUNDS.get(mesh, Document.MESH_BOUNDS.Box)


# Selection frame of a 2D node (Jet pixels mapped onto the displayed image).
func _drawControl(box: Rect2, imageRect: Rect2, corners: bool = true):
	var k := imageRect.size.x / W
	var frame := Rect2(imageRect.position + box.position * k, box.size * k)
	var color := Color("ffb35c")
	overlay.draw_rect(frame, color, false, 1.5)

	if not corners: return

	for corner in [frame.position, Vector2(frame.end.x, frame.position.y), frame.end, Vector2(frame.position.x, frame.end.y)]:
		overlay.draw_rect(Rect2(corner - Vector2(3, 3), Vector2(6, 6)), color)


# Topmost visible 2D node under a Jet pixel (later nodes draw on top), or 0.
func _controlAt(virtual: Vector2) -> int:
	if not controlRect.is_valid(): return 0

	var found := [0]
	var hidden := {}
	Document.walk(root, func(n, p, _d):
		if not bool(n.get("visible", true)) or hidden.has(int(p.get("id", 0))):
			hidden[int(n.id)] = true
			return
		if Document.isControl(str(n.type)) and (controlRect.call(n) as Rect2).has_point(virtual): found[0] = int(n.id))
	if found[0] == 0 and bridge != null:
		#2D sprites: what the runtime drew there (they may be rotated, scaled or seen through a Camera2D).
		var hit: int = bridge.pick(int(virtual.x), int(virtual.y))
		var node := Document.find(root, hit) if hit > 0 else {}

		if not node.is_empty() and Document.is2D(str(node.type)): found[0] = hit

	return found[0]


func _virtual(at: Vector2) -> Vector2:
	var rect := _imageRect()
	return (at - rect.position) / (rect.size.x / W)


func _beginMove2D(id: int, at: Vector2):
	var node := Document.find(root, id)
	var p: Array = node.get("position", [0, 0])
	_drag = {"id": id, "origin": Vector2(float(p[0]), float(p[1])), "press": _virtual(at), "zoom": Vector2.ONE}

	if mode_2d:
		#the 2D view zooms the Controls too.
		_drag.zoom = Vector2(canvas_zoom, canvas_zoom)
	elif Document.is2D(str(node.type)):
		#screen pixels are canvas pixels times the current Camera2D's zoom.
		Document.walk(root, func(n, _p, _d):
			if str(n.type) == "Camera2D" and bool(n.get("enabled", true)) and _drag.zoom == Vector2.ONE:
				var z: Array = n.get("zoom", [1.0, 1.0])
				_drag.zoom = Vector2(maxf(float(z[0]), 0.01), maxf(float(z[1]), 0.01)))
	_nav = Nav.MOVE_2D


func _updateMove2D(at: Vector2, final: bool):
	if _drag.is_empty(): return

	var target: Vector2 = (_drag.origin + (_virtual(at) - _drag.press) / _drag.get("zoom", Vector2.ONE)).round()

	if snap: target = target.snapped(Vector2(8, 8))

	if target != _drag.origin: _drag.moved = true
	#a plain click selects without leaving an empty undo step.
	if _drag.get("moved", false): control_moved.emit(int(_drag.id), target, final)


func _drawGrid():
	var step := 1.0 if distance < 40 else 10.0
	var extent := int(clampf(distance * 2.5, 10.0, 200.0) / step)
	var center := Vector3(snappedf(pivot.x, step), 0, snappedf(pivot.z, step))

	for i in range(-extent, extent + 1):
		var x := center.x + i * step
		var z := center.z + i * step
		var fade := 1.0 - absf(float(i)) / extent
		var minor := Color(1, 1, 1, 0.06 * fade + 0.02)
		var major := Color(1, 1, 1, 0.11 * fade + 0.03)
		var cx := minor if int(round(x / step)) % 5 != 0 else major
		var cz := minor if int(round(z / step)) % 5 != 0 else major

		if absf(x) < 0.0001: cx = Color(Style.AXIS[2], 0.55)

		if absf(z) < 0.0001: cz = Color(Style.AXIS[0], 0.55)

		_segment(Vector3(x, 0, center.z - extent * step), Vector3(x, 0, center.z + extent * step), cx)
		_segment(Vector3(center.x - extent * step, 0, z), Vector3(center.x + extent * step, 0, z), cz)


func _drawBox(t: Transform3D, low: Vector3, high: Vector3, color: Color):
	var corners := []

	for i in 8:
		corners.append(t * Vector3(high.x if i & 1 else low.x, high.y if i & 2 else low.y, high.z if i & 4 else low.z))

	for edge in [[0, 1], [2, 3], [4, 5], [6, 7], [0, 2], [1, 3], [4, 6], [5, 7], [0, 4], [1, 5], [2, 6], [3, 7]]:
		_segment(corners[edge[0]], corners[edge[1]], color, 1.5)


# Collision shapes in Godot's debug colour (cyan; dim when disabled).
func _drawCollision(node: Dictionary, t: Transform3D, is_selected: bool):
	var color := Color(0.35, 0.85, 1.0, 0.95 if is_selected else 0.6)

	if bool(node.get("disabled", false)): color = Color(0.6, 0.6, 0.6, 0.35)

	match str(node.get("shape", "Box")):
		"Box":
			var s: Array = node.get("size", [1, 1, 1])
			var half := Vector3(float(s[0]), float(s[1]), float(s[2])) * 0.5
			_drawBox(t, -half, half, color)
		"Sphere":
			var r := float(node.get("radius", 0.5))

			for axes in [[Vector3.RIGHT, Vector3.UP], [Vector3.RIGHT, Vector3.BACK], [Vector3.UP, Vector3.BACK]]:
				_drawCircle(t, Vector3.ZERO, axes[0] * r, axes[1] * r, color)
		"Capsule":
			var r := float(node.get("radius", 0.5))
			var half := maxf(float(node.get("height", 2.0)) * 0.5 - r, 0.0)

			for y in [-half, half]: _drawCircle(t, Vector3(0, y, 0), Vector3.RIGHT * r, Vector3.BACK * r, color)

			for side in [Vector3.RIGHT, Vector3.BACK, Vector3.LEFT, Vector3.FORWARD]:
				_segment(t * (side * r + Vector3(0, -half, 0)), t * (side * r + Vector3(0, half, 0)), color, 1.0)

			for side in [Vector3.RIGHT, Vector3.BACK]:
				_drawArc(t, Vector3(0, half, 0), side * r, Vector3.UP * r, color)
				_drawArc(t, Vector3(0, -half, 0), side * r, Vector3.DOWN * r, color)


# CollisionShape2D: its outline where the runtime placed it (through the Camera2D), in the 3D shapes' colour.
func _drawShape2D(node: Dictionary, is_selected: bool, imageRect: Rect2):
	if bridge == null: return

	var points: PackedVector2Array = bridge.shape_outline(int(node.id))

	if points.size() < 3: return

	var color := Color(0.35, 0.85, 1.0, 0.95 if is_selected else 0.6)

	if bool(node.get("disabled", false)): color = Color(0.6, 0.6, 0.6, 0.35)

	var k := imageRect.size.x / W
	var outline := PackedVector2Array()

	for point in points: outline.append(imageRect.position + point * k)

	outline.append(outline[0])
	overlay.draw_polyline(outline, color, 1.0, true)
	#one way: the top edge (the side bodies land on) stands out, like Godot's arrow.
	if bool(node.get("one_way_collision", false)) and str(node.get("shape", "Rectangle")) == "Rectangle":
		overlay.draw_line(outline[0], outline[1], color, 3.0, true)


# CPUParticles3D: emission shape and the spread cone around Direction (1 m long).
func _drawParticles(node: Dictionary, t: Transform3D, is_selected: bool):
	var color := Color(1.0, 0.78, 0.3, 0.95 if is_selected else 0.55)

	match str(node.get("emission_shape", "Point")):
		"Sphere":
			var r := float(node.get("emission_sphere_radius", 1.0))

			for axes in [[Vector3.RIGHT, Vector3.UP], [Vector3.RIGHT, Vector3.BACK], [Vector3.UP, Vector3.BACK]]:
				_drawCircle(t, Vector3.ZERO, axes[0] * r, axes[1] * r, color)
		"Box":
			var e: Array = node.get("emission_box_extents", [1, 1, 1])
			var half := Vector3(float(e[0]), float(e[1]), float(e[2]))
			_drawBox(t, -half, half, color)

	if not is_selected: return

	var d: Array = node.get("direction", [1, 0, 0])
	var axis := Vector3(float(d[0]), float(d[1]), float(d[2]))

	if axis.length_squared() < 1e-8: return

	axis = axis.normalized()
	var u := axis.cross(Vector3.UP if absf(axis.y) < 0.9 else Vector3.RIGHT).normalized()
	var v := axis.cross(u)
	var spread := deg_to_rad(clampf(float(node.get("spread", 45.0)), 0.0, 180.0))
	var frame := Transform3D(t.basis.orthonormalized(), t.origin)
	var tip := axis * cos(spread)
	var ring := sin(spread)
	_segment(t.origin, frame * axis, color, 1.5)

	for side in [u, -u, v, -v]: _segment(t.origin, frame * (tip + side * ring), color, 1.0)

	_drawCircle(frame, tip, u * ring, v * ring, color)


func _drawCircle(t: Transform3D, center: Vector3, u: Vector3, v: Vector3, color: Color):
	var previous := t * (center + u)

	for i in range(1, 33):
		var a := TAU * i / 32.0
		var point := t * (center + u * cos(a) + v * sin(a))
		_segment(previous, point, color, 1.0)
		previous = point


# Half circle from -u through v to +u (capsule caps).
func _drawArc(t: Transform3D, center: Vector3, u: Vector3, v: Vector3, color: Color):
	var previous := t * (center - u)

	for i in range(1, 17):
		var a := PI * i / 16.0
		var point := t * (center - u * cos(a) + v * sin(a))
		_segment(previous, point, color, 1.0)
		previous = point


func _drawCamera(t: Transform3D, cameraFov: float, is_selected: bool):
	var color := Color("d28cff") if is_selected else Color(0.82, 0.55, 1.0, 0.45)
	var b := t.basis.orthonormalized()
	var depth := 0.8
	var halfH := tan(deg_to_rad(cameraFov) * 0.5) * depth
	var halfW := halfH * W / H
	var o := t.origin
	var corners := []

	for c in [Vector2(-1, -1), Vector2(1, -1), Vector2(1, 1), Vector2(-1, 1)]:
		corners.append(o + b * Vector3(c.x * halfW, c.y * halfH, -depth))

	for i in 4:
		_segment(o, corners[i], color)
		_segment(corners[i], corners[(i + 1) % 4], color)

	_segment(o + b * Vector3(-halfW * 0.4, halfH * 1.15, -depth), o + b * Vector3(halfW * 0.4, halfH * 1.15, -depth), color)
	_segment(o + b * Vector3(halfW * 0.4, halfH * 1.15, -depth), o + b * Vector3(0, halfH * 1.5, -depth), color)
	_segment(o + b * Vector3(0, halfH * 1.5, -depth), o + b * Vector3(-halfW * 0.4, halfH * 1.15, -depth), color)


func _drawLight(t: Transform3D, is_selected: bool):
	var color := Color("ffd76a") if is_selected else Color(1.0, 0.84, 0.42, 0.5)
	var direction := -t.basis.orthonormalized().z
	var length := 1.2
	var tip := t.origin + direction * length
	_segment(t.origin, tip, color, 2.0 if is_selected else 1.0)
	var side := direction.cross(Vector3.UP if absf(direction.y) < 0.9 else Vector3.RIGHT).normalized() * 0.12
	_segment(tip, tip - direction * 0.25 + side, color)
	_segment(tip, tip - direction * 0.25 - side, color)


func _gizmoAxes(t: Transform3D, local: bool) -> Array:
	if local:
		var b := t.basis.orthonormalized()
		return [b.x, b.y, b.z]

	return [Vector3.RIGHT, Vector3.UP, Vector3.BACK]


func _axisColor(axis: int) -> Color:
	var color: Color = Style.AXIS[axis]

	if axis == _hoverAxis or (not _drag.is_empty() and _drag.axis == axis): return color.lightened(0.45)

	return color


func _drawMove(t: Transform3D):
	var length := GIZMO_PIXELS * _worldPerPixel(t.origin)
	var axes := _gizmoAxes(t, localSpace)

	for axis in 3:
		var tip: Vector3 = t.origin + axes[axis] * length
		_segment(t.origin, tip, _axisColor(axis), 3.0)
		var a = project(t.origin + axes[axis] * length * 0.82)
		var b = project(tip)

		if a != null and b != null:
			var direction: Vector2 = (b - a).normalized()
			var normal := Vector2(-direction.y, direction.x) * 6.0
			overlay.draw_colored_polygon(PackedVector2Array([b + direction * 6.0, a + normal, a - normal]), _axisColor(axis))

	var center = project(t.origin)

	if center != null: overlay.draw_circle(center, 3.5, Color(1, 1, 1, 0.9))


func _drawScale(t: Transform3D):
	var length := GIZMO_PIXELS * _worldPerPixel(t.origin)
	var axes := _gizmoAxes(t, true)

	for axis in 3:
		var tip: Vector3 = t.origin + axes[axis] * length
		_segment(t.origin, tip, _axisColor(axis), 3.0)
		var b = project(tip)

		if b != null: overlay.draw_rect(Rect2(b - Vector2(5, 5), Vector2(10, 10)), _axisColor(axis))

	var center = project(t.origin)

	if center != null: overlay.draw_circle(center, 3.5, Color(1, 1, 1, 0.9))


func _ringPoints(t: Transform3D, axis: int) -> Array:
	var axes := _gizmoAxes(t, localSpace)
	var radius := GIZMO_PIXELS * _worldPerPixel(t.origin)
	var u: Vector3 = axes[(axis + 1) % 3]
	var v: Vector3 = axes[(axis + 2) % 3]
	var points := []

	for i in 49:
		var angle := TAU * i / 48.0
		points.append(t.origin + (u * cos(angle) + v * sin(angle)) * radius)

	return points


func _drawRotate(t: Transform3D):
	for axis in 3:
		var points := _ringPoints(t, axis)

		for i in 48:
			_segment(points[i], points[i + 1], _axisColor(axis), 2.5)

	var center = project(t.origin)

	if center != null: overlay.draw_circle(center, 3.0, Color(1, 1, 1, 0.8))


func _drawAxesCross(t: Transform3D):
	var length := 30.0 * _worldPerPixel(t.origin)
	var axes := _gizmoAxes(t, true)

	for axis in 3:
		_segment(t.origin, t.origin + axes[axis] * length, Color(Style.AXIS[axis], 0.8), 1.5)

func _input_event(event: InputEvent):
	if mode_2d:
		_input2D(event)
		return

	if event is InputEventMouseButton: _mouseButton(event)
	elif event is InputEventMouseMotion: _mouseMotion(event)
	elif event is InputEventPanGesture:
		if event.shift_pressed: _pan(-event.delta * 12.0)
		else: _orbit(-event.delta * 12.0)
		area.accept_event()
	elif event is InputEventMagnifyGesture:
		_zoom(1.0 / event.factor)
		area.accept_event()
	elif event is InputEventKey and event.pressed:
		_key(event)


func _mouseButton(event: InputEventMouseButton):
	area.grab_focus()
	var emulate: bool = event.button_index == MOUSE_BUTTON_LEFT and event.alt_pressed

	if event.button_index == MOUSE_BUTTON_MIDDLE or emulate:
		if event.pressed and not previewCamera:
			_nav = Nav.PAN if event.shift_pressed else (Nav.ZOOM if event.ctrl_pressed else Nav.ORBIT)
		elif not event.pressed and _nav in [Nav.ORBIT, Nav.PAN, Nav.ZOOM]:
			_nav = Nav.NONE
	elif event.button_index == MOUSE_BUTTON_RIGHT:
		if event.pressed and not previewCamera:
			_nav = Nav.FREELOOK
			Input.mouse_mode = Input.MOUSE_MODE_CAPTURED
		elif not event.pressed and _nav == Nav.FREELOOK:
			_nav = Nav.NONE
			Input.mouse_mode = Input.MOUSE_MODE_VISIBLE

			if DisplayServer.get_name() != "Wayland": area.warp_mouse(event.position)
	elif event.button_index == MOUSE_BUTTON_LEFT:
		if event.pressed and _onNavGizmo(event.position):
			#Godot's navigation gizmo: dragging orbits, a click on an axis looks along it
			_leftDown = true
			_press = event.position
			_navDrag = true
			_nav = Nav.ORBIT
		elif not event.pressed and _navDrag:
			_leftDown = false
			_navDrag = false
			_nav = Nav.NONE

			if _press.distance_to(event.position) < 4.0 and _hoverNav >= 0: _onViewMenu([4, 5, 0, 1, 2, 3][_hoverNav])
		elif event.pressed:
			_leftDown = true
			_press = event.position

			if not playing and _hoverAxis >= 0 and tool != Tool.SELECT: _beginDrag(event.position)
			elif not playing and not previewCamera and _imageRect().has_point(event.position):
				#2D nodes are moved by dragging them, as in Godot's 2D editor.
				var control := _controlAt(_virtual(event.position))

				if control > 0:
					if control != selected: node_picked.emit(control)

					_beginMove2D(control, event.position)
		else:
			_leftDown = false

			if _nav == Nav.GIZMO:
				_endDrag()
			elif _nav == Nav.MOVE_2D:
				_nav = Nav.NONE
				_updateMove2D(event.position, true)
				_drag = {}
			elif _press.distance_to(event.position) < 4.0:
				_click(event.position)
	elif event.pressed and event.button_index in [MOUSE_BUTTON_WHEEL_UP, MOUSE_BUTTON_WHEEL_DOWN]:
		var up: bool = event.button_index == MOUSE_BUTTON_WHEEL_UP

		if _nav == Nav.FREELOOK:
			flySpeed = clampf(flySpeed * (1.15 if up else 1 / 1.15), 0.2, 200.0)
		elif not previewCamera:
			_zoom(1 / 1.08 if up else 1.08)

	area.accept_event()


func _mouseMotion(event: InputEventMouseMotion):
	match _nav:
		Nav.ORBIT: _orbit(event.relative)
		Nav.PAN: _pan(event.relative)
		Nav.ZOOM: _zoom(exp(event.relative.y * 0.01))
		Nav.FREELOOK:
			var eye := editorEye()
			yaw -= event.relative.x * ORBIT_SPEED
			pitch = clampf(pitch - event.relative.y * ORBIT_SPEED, -PI * 0.5 + 0.001, PI * 0.5 - 0.001)
			pivot = eye - editorBasis() * Vector3(0, 0, distance)
			_updateView()

		Nav.GIZMO: _updateDrag(event.position)
		Nav.MOVE_2D: _updateMove2D(event.position, false)
		_:
			var nav := _navAxisAt(event.position)
			var axis := _pickAxis(event.position) if not playing and not _leftDown and nav < 0 and not _onNavGizmo(event.position) else -1

			if axis != _hoverAxis or nav != _hoverNav:
				_hoverAxis = axis
				_hoverNav = nav
				overlay.queue_redraw()

	area.accept_event()

# Godot's 2D editor: middle or right button (or Alt+left) pans, the wheel zooms where the cursor is, left selects and drags.
func _input2D(event: InputEvent):
	#the TileMap panel's tools take the left and right buttons (and their keys); the middle button still pans
	if _tilePainting():
		if event is InputEventMouseButton: area.grab_focus()

		if tileEditor.viewportInput(self, event):
			overlay.queue_redraw()
			area.accept_event()
			return

	if event is InputEventMouseButton:
		area.grab_focus()
		var pan: bool = event.button_index in [MOUSE_BUTTON_MIDDLE, MOUSE_BUTTON_RIGHT] or (event.button_index == MOUSE_BUTTON_LEFT and event.alt_pressed)

		if pan:
			if event.pressed: _nav = Nav.PAN
			elif _nav == Nav.PAN: _nav = Nav.NONE
		elif event.button_index == MOUSE_BUTTON_LEFT:
			if event.pressed:
				_leftDown = true
				_press = event.position

				if not playing: _press2D(event.position)
			else:
				_leftDown = false

				if _nav == Nav.EDIT_2D:
					_nav = Nav.NONE
					_updateEdit2D(event.position, true, event.shift_pressed, event.ctrl_pressed)
					_drag = {}
					overlay.queue_redraw()
				elif _press.distance_to(event.position) < 4.0:
					_click(event.position)
		elif event.pressed and event.button_index in [MOUSE_BUTTON_WHEEL_UP, MOUSE_BUTTON_WHEEL_DOWN]:
			_zoom2D(1.1 if event.button_index == MOUSE_BUTTON_WHEEL_UP else 1 / 1.1, event.position)
	elif event is InputEventMouseMotion:
		if _nav == Nav.PAN: _pan2D(event.relative)
		elif _nav == Nav.EDIT_2D: _updateEdit2D(event.position, false, event.shift_pressed, event.ctrl_pressed)
		elif not _leftDown and not playing:
			var hover := _handleAt2D(event.position)

			if not _sameHandle(hover, _hover2D):
				_hover2D = hover
				area.mouse_default_cursor_shape = _cursorFor(hover)
				overlay.queue_redraw()
	elif event is InputEventPanGesture:
		_pan2D(-event.delta * 12.0)
	elif event is InputEventMagnifyGesture:
		_zoom2D(event.factor, area.get_local_mouse_position())
	elif event is InputEventKey and event.pressed:
		if event.keycode in [KEY_LEFT, KEY_RIGHT, KEY_UP, KEY_DOWN] and not event.ctrl_pressed and not event.alt_pressed:
			if not _nudge2D(event.keycode, event.shift_pressed): return
		elif event.echo: return
		elif event.ctrl_pressed and event.keycode == KEY_D: duplicate_requested.emit()
		elif event.keycode == KEY_DELETE: delete_requested.emit()
		elif event.ctrl_pressed or event.alt_pressed: return
		elif event.keycode == KEY_Q: _setTool(Tool.SELECT)
		elif event.keycode == KEY_W: _setTool(Tool.MOVE)
		elif event.keycode == KEY_E: _setTool(Tool.ROTATE)
		elif event.keycode == KEY_S: _setTool(Tool.SCALE)
		elif event.keycode == KEY_Y: _snapButton.button_pressed = not _snapButton.button_pressed
		elif event.keycode == KEY_F: focusSelection()
		else: return

	area.accept_event()


# The 2D node or Control drawn under a point of the view (the runtime drew the canvas, so it knows).
func _pick2D(at: Vector2) -> int:
	if bridge == null: return 0

	var virtual := _virtual(at)
	var hit: int = bridge.pick(int(virtual.x), int(virtual.y))
	var node := Document.find(root, hit) if hit > 0 else {}
	return hit if not node.is_empty() and (Document.is2D(str(node.type)) or Document.isControl(str(node.type))) else 0


func _drawOverlay2D(rect: Rect2):
	overlay.draw_set_transform(-overlay.position)

	if show_grid: _drawGrid2D(rect)
	#the game's screen at the canvas origin, as Godot draws the viewport's rectangle.
	_drawCanvasRect(Rect2(0, 0, W, H), Color(0.68, 0.55, 1.0, 0.9), 1.5)
	var nodes := []
	Document.walk(root, func(n, _p, _d): nodes.append(n))

	for node in nodes:
		var type := str(node.type)

		if type == "CollisionShape2D":
			_drawShape2D(node, int(node.id) == selected, rect)
		elif type == "Camera2D":
			var t := Document.canvas_transform(root, int(node.id))
			var offset: Array = node.get("offset", [0.0, 0.0])
			var zoom: Array = node.get("zoom", [1.0, 1.0])
			var size := Vector2(W / maxf(float(zoom[0]), 0.01), H / maxf(float(zoom[1]), 0.01))
			var center: Vector2 = t.origin + Vector2(float(offset[0]), float(offset[1]))
			_drawCanvasRect(Rect2(center - size * 0.5, size), Color(Style.ACCENT if int(node.id) == selected else Color(0.5, 0.75, 1.0), 0.8), 1.0)

	#painting tiles: the TileMap panel's grid and preview instead of the selection's gizmos, as in Godot
	if _tilePainting():
		tileEditor.drawOverlay(self, overlay)
		return

	var node := Document.find(root, selected) if selected > 0 else {}

	if node.is_empty(): return

	var type := str(node.type)

	if Document.isControl(type) and controlRect.is_valid():
		var box: Rect2 = controlRect.call(node)
		var resizable := not playing and tool in [Tool.SELECT, Tool.MOVE] and node.has("size")
		_drawControl(Rect2((box.position - canvas_origin) * canvas_zoom, box.size * canvas_zoom), rect, not resizable)
	elif Document.is2D(type):
		var outline := _spriteOutline(node)
		var drawn: Rect2i = bridge.drawn_rect(selected) if bridge != null else Rect2i()
		var at := canvasToArea(Document.canvas_transform(root, selected).origin)

		if outline.size() > 0:
			overlay.draw_polyline(outline, Color("ffb35c"), 1.5)
		elif drawn.has_area():
			_drawControl(Rect2(drawn), rect, false)

		if (outline.is_empty() and not drawn.has_area()) or tool == Tool.SELECT:
			overlay.draw_line(at - Vector2(8, 0), at + Vector2(8, 0), Color("ffb35c"), 2.0)
			overlay.draw_line(at - Vector2(0, 8), at + Vector2(0, 8), Color("ffb35c"), 2.0)

	_drawGizmo2D()

	if _nav == Nav.EDIT_2D and not str(_drag.get("message", "")).is_empty():
		var font := get_theme_default_font()
		var at := Vector2(12, area.size.y - 12)
		overlay.draw_string(font, at + Vector2(1, 1), _drag.message, HORIZONTAL_ALIGNMENT_LEFT, -1, 14, Color(0, 0, 0, 0.8))
		overlay.draw_string(font, at, _drag.message, HORIZONTAL_ALIGNMENT_LEFT, -1, 14, Color.WHITE)


# Godot's 2D gizmos for the selected node, in view coordinates. Shape and resize handles come first, so they win.
func _handles2D() -> Array:
	var out := []
	var node := Document.find(root, selected) if selected > 0 and not playing and mode_2d and not _tilePainting() else {}

	if node.is_empty(): return out

	var type := str(node.type)

	if type == "CollisionShape2D":
		var t := Document.canvas_transform(root, selected)
		var shape := str(node.get("shape", "Rectangle"))

		if shape == "Rectangle":
			var s: Array = node.get("size", [20.0, 20.0])
			var half := Vector2(float(s[0]), float(s[1])) * 0.5
			var sides := [Vector2i(1, 0), Vector2i(0, 1), Vector2i(1, 1)]
			#small on screen, eight handles would cover the shape
			if canvasToArea(t * half).distance_to(canvasToArea(t * -half)) > 56.0:
				sides += [Vector2i(-1, 0), Vector2i(0, -1), Vector2i(-1, -1), Vector2i(1, -1), Vector2i(-1, 1)]

			for side in sides:
				out.append({"kind": "shape", "side": side, "at": canvasToArea(t * (half * Vector2(side)))})
		else:
			out.append({"kind": "shape", "param": "radius", "at": canvasToArea(t * Vector2(float(node.get("radius", 10.0)), 0))})

			if shape == "Capsule":
				out.append({"kind": "shape", "param": "height", "at": canvasToArea(t * Vector2(0, float(node.get("height", 30.0)) * 0.5))})

	if Document.isControl(type):
		if tool in [Tool.SELECT, Tool.MOVE] and node.has("size") and controlRect.is_valid():
			var box: Rect2 = controlRect.call(node)
			var a := canvasToArea(box.position)
			var b := canvasToArea(box.end)

			for y in [-1, 0, 1]:
				for x in [-1, 0, 1]:
					if x != 0 or y != 0:
						out.append({"kind": "resize", "side": Vector2i(x, y), "at": Vector2(lerpf(a.x, b.x, (x + 1) * 0.5), lerpf(a.y, b.y, (y + 1) * 0.5))})

		return out

	if not Document.is2D(type): return out

	var g := Document.canvas_transform(root, selected)
	var o := canvasToArea(g.origin)
	var ux := g.x.normalized() if g.x.length() > 0.0001 else Vector2.RIGHT
	var uy := g.y.normalized() if g.y.length() > 0.0001 else Vector2.DOWN

	match tool:
		Tool.MOVE:
			out.append({"kind": "move", "axis": 0, "dir": ux, "from": o + ux * 14.0, "at": o + ux * GIZMO_2D})
			out.append({"kind": "move", "axis": 1, "dir": uy, "from": o + uy * 14.0, "at": o + uy * GIZMO_2D})
		Tool.SCALE:
			out.append({"kind": "scale", "axis": -1, "at": o})
			out.append({"kind": "scale", "axis": 0, "dir": ux, "from": o + ux * 10.0, "at": o + ux * GIZMO_2D})
			out.append({"kind": "scale", "axis": 1, "dir": uy, "from": o + uy * 10.0, "at": o + uy * GIZMO_2D})
		Tool.ROTATE:
			out.append({"kind": "rotate", "at": o})

	return out


func _handleAt2D(at: Vector2) -> Dictionary:
	for h in _handles2D():
		match str(h.kind):
			"rotate":
				if absf(at.distance_to(h.at) - RING_2D) < 6.0: return h
			"move", "scale":
				if at.distance_to(h.at) < 8.0 or (h.has("from") and _distanceToSegment(at, h.from, h.at) < 5.0): return h
			_:
				if at.distance_to(h.at) < 7.0: return h

	return {}


static func _sameHandle(a: Dictionary, b: Dictionary) -> bool:
	return a.get("kind", "") == b.get("kind", "") and a.get("axis", -2) == b.get("axis", -2) \
		and a.get("side", Vector2i.ZERO) == b.get("side", Vector2i.ZERO) and a.get("param", "") == b.get("param", "")


func _cursorFor(handle: Dictionary) -> Control.CursorShape:
	var side: Vector2i = handle.get("side", Vector2i.ZERO)

	if handle.get("param", "") == "radius": side = Vector2i(1, 0)
	elif handle.get("param", "") == "height": side = Vector2i(0, 1)

	if side.x != 0 and side.y != 0: return Control.CURSOR_FDIAGSIZE if side.x == side.y else Control.CURSOR_BDIAGSIZE

	if side.x != 0: return Control.CURSOR_HSIZE

	if side.y != 0: return Control.CURSOR_VSIZE

	return Control.CURSOR_ARROW if handle.is_empty() else Control.CURSOR_MOVE


func _drawGizmo2D():
	var active: Dictionary = _drag.get("handle", {}) if _nav == Nav.EDIT_2D else _hover2D

	for h in _handles2D():
		var hot := _sameHandle(h, active)

		match str(h.kind):
			"move", "scale":
				if not h.has("dir"):
					overlay.draw_rect(Rect2(h.at - Vector2(5, 5), Vector2(10, 10)), Color(1, 1, 1, 1.0 if hot else 0.75), false, 2.0)
					continue

				var color: Color = Style.AXIS[int(h.axis)]

				if hot: color = color.lightened(0.45)

				overlay.draw_line(h.from, h.at, color, 2.0, true)

				if h.kind == "move":
					var d: Vector2 = h.dir
					var n := Vector2(-d.y, d.x)
					overlay.draw_colored_polygon(PackedVector2Array([h.at + d * 10.0, h.at + n * 5.0, h.at - n * 5.0]), color)
				else:
					overlay.draw_rect(Rect2(h.at - Vector2(4.5, 4.5), Vector2(9, 9)), color)
			"rotate":
				overlay.draw_arc(h.at, RING_2D, 0.0, TAU, 72, Color(0.85, 0.9, 1.0, 0.95 if hot else 0.5), 2.0 if hot else 1.5, true)
				overlay.draw_circle(h.at, 3.0, Color(0.85, 0.9, 1.0))

				if _nav == Nav.EDIT_2D: overlay.draw_line(h.at, area.get_local_mouse_position(), Color(0.85, 0.9, 1.0, 0.6), 1.0, true)
			"resize":
				var box := Rect2(h.at - Vector2(4, 4), Vector2(8, 8))
				overlay.draw_rect(box, Color("ffb35c").lightened(0.4) if hot else Color("ffb35c"))
				overlay.draw_rect(box, Color(0, 0, 0, 0.6), false, 1.0)
			"shape":
				overlay.draw_circle(h.at, 5.0 if hot else 4.0, Color(1.0, 0.45, 0.3))
				overlay.draw_arc(h.at, 5.0 if hot else 4.0, 0.0, TAU, 16, Color(1, 1, 1, 0.9), 1.0, true)


# A sprite's frame on the canvas, rotated and scaled with the node, as Godot outlines it.
func _spriteOutline(node: Dictionary) -> PackedVector2Array:
	var out := PackedVector2Array()

	if not str(node.type) in ["Sprite2D", "AnimatedSprite2D"] or not textureSize.is_valid(): return out

	var size := Vector2(textureSize.call(str(node.get("texture", ""))))

	if size == Vector2.ZERO: return out

	size /= Vector2(maxi(1, int(node.get("hframes", 1))), maxi(1, int(node.get("vframes", 1))))
	#mirroring appends a flipped copy
	size *= Vector2(2 if bool(node.get("mirror_h", false)) else 1, 2 if bool(node.get("mirror_v", false)) else 1)
	var offset: Array = node.get("offset", [0.0, 0.0])
	var low := Vector2(float(offset[0]), float(offset[1])) - (size * 0.5 if bool(node.get("centered", true)) else Vector2.ZERO)
	var t := Document.canvas_transform(root, int(node.id))

	for corner in [low, low + Vector2(size.x, 0), low + size, low + Vector2(0, size.y), low]:
		out.append(canvasToArea(t * corner))

	return out


func _canvasScale() -> float:
	return canvas_zoom * _imageRect().size.x / W


# A press in the 2D view: a gizmo handle, or the node under the cursor, which the tool then moves, turns or scales.
func _press2D(at: Vector2):
	var handle := _handleAt2D(at)

	if not handle.is_empty():
		_beginEdit2D(selected, handle, at)
		return

	if not _imageRect().has_point(at): return

	var hit := _pick2D(at)

	if hit <= 0: return

	if hit != selected: node_picked.emit(hit)

	var kind := "rotate" if tool == Tool.ROTATE else "scale" if tool == Tool.SCALE else "move"

	if kind != "move" and not Document.is2D(str(Document.find(root, hit).get("type", ""))): return

	_beginEdit2D(hit, {"kind": kind, "axis": -1}, at)


func _beginEdit2D(id: int, handle: Dictionary, at: Vector2):
	var node := Document.find(root, id)

	if node.is_empty(): return

	var parent := Document.parentOf(root, id)
	var p: Array = node.get("position", [0.0, 0.0])
	var s: Array = node.get("scale", [1.0, 1.0])
	_drag = {"id": id, "handle": handle, "press": at, "last": at, "turn": 0.0,
		"position": Vector2(float(p[0]), float(p[1])), "rotation": float(node.get("rotation_degrees", 0.0)),
		"scale": Vector2(float(s[0]), float(s[1])), "global": Document.canvas_transform(root, id),
		"parent": Document.canvas_transform(root, int(parent.id)) if not parent.is_empty() else Transform2D.IDENTITY}

	if Document.isControl(str(node.type)) and controlRect.is_valid(): _drag.rect = controlRect.call(node)

	_nav = Nav.EDIT_2D


# Shift keeps a move on one axis or a scale uniform; Ctrl snaps like the Snap button.
func _updateEdit2D(at: Vector2, final: bool, shift: bool, ctrl: bool):
	if _drag.is_empty(): return

	var id: int = _drag.id
	var node := Document.find(root, id)

	if node.is_empty(): return

	var handle: Dictionary = _drag.handle
	var g: Transform2D = _drag.global
	var o := canvasToArea(g.origin)
	var snapping := snap or ctrl
	var step := 8.0 if snapping else 1.0
	var press: Vector2 = _drag.press
	var delta := (at - press) / _canvasScale()
	var values := {}
	var message := ""

	match str(handle.kind):
		"move":
			if handle.has("dir"): delta = handle.dir * delta.dot(handle.dir)
			elif shift: delta = Vector2(delta.x, 0) if absf(delta.x) >= absf(delta.y) else Vector2(0, delta.y)
			var target: Vector2

			if Document.isControl(str(node.type)):
				target = (_drag.position + delta).round()

				if snapping: target = target.snapped(Vector2(8, 8))
			else:
				var origin: Vector2 = g.origin + delta

				if snapping: origin = origin.snapped(Vector2(8, 8))

				target = ((_drag.parent as Transform2D).affine_inverse() * origin).round()

			values.position = [target.x, target.y]
			message = "Position: (%d, %d)" % [target.x, target.y]
		"rotate":
			var v0: Vector2 = _drag.last - o
			var v1 := at - o

			if v0.length() > 2.0 and v1.length() > 2.0:
				_drag.turn += v0.angle_to(v1)
				_drag.last = at

			var degrees := snappedf(float(_drag.rotation) + rad_to_deg(_drag.turn), 15.0 if snapping else 0.1)
			degrees = wrapf(degrees, -180.0, 180.0)
			values.rotation_degrees = degrees
			message = "Rotation: %.1f°" % degrees
		"scale":
			var ratio := Vector2.ONE

			if int(handle.get("axis", -1)) < 0:
				var r := (at - o).length() / maxf((press - o).length(), 8.0)
				ratio = Vector2(r, r)
			else:
				var d: Vector2 = handle.dir
				var p0 := (press - o).dot(d)

				if absf(p0) < 4.0: return

				var r := (at - o).dot(d) / p0
				ratio = Vector2(r, r) if shift else (Vector2(r, 1.0) if int(handle.axis) == 0 else Vector2(1.0, r))

			var scale: Vector2 = _drag.scale * ratio

			for i in 2:
				scale[i] = snappedf(scale[i], 0.1 if snapping else 0.01)

				if absf(scale[i]) < 0.01: scale[i] = -0.01 if scale[i] < 0 else 0.01

			values.scale = [scale.x, scale.y]
			message = "Scale: (%.2f, %.2f)" % [scale.x, scale.y]
		"resize":
			var box: Rect2 = _drag.rect
			var side: Vector2i = handle.side
			var low := box.position
			var high := box.end

			if side.x < 0: low.x = minf(snappedf(low.x + delta.x, step), high.x - 1)

			if side.x > 0: high.x = maxf(snappedf(high.x + delta.x, step), low.x + 1)

			if side.y < 0: low.y = minf(snappedf(low.y + delta.y, step), high.y - 1)

			if side.y > 0: high.y = maxf(snappedf(high.y + delta.y, step), low.y + 1)

			var position: Vector2 = _drag.position + (low - box.position)
			values.position = [position.x, position.y]
			values.size = [high.x - low.x, high.y - low.y]
			message = "Size: (%d, %d)" % [high.x - low.x, high.y - low.y]
		"shape":
			if absf(g.determinant()) < 0.000001: return

			var local := g.affine_inverse() * areaToCanvas(at)

			if handle.has("side"):
				var s: Array = node.get("size", [20.0, 20.0])
				var size := Vector2(float(s[0]), float(s[1]))

				if handle.side.x != 0: size.x = maxf(snappedf(absf(local.x) * 2.0, step), 1.0)

				if handle.side.y != 0: size.y = maxf(snappedf(absf(local.y) * 2.0, step), 1.0)

				values.size = [size.x, size.y]
				message = "Size: (%d, %d)" % [size.x, size.y]
			elif handle.param == "radius":
				values.radius = maxf(snappedf(absf(local.x), step), 1.0)
				message = "Radius: %d" % values.radius
			else:
				values.height = maxf(snappedf(absf(local.y) * 2.0, step), float(node.get("radius", 10.0)) * 2.0)
				message = "Height: %d" % values.height

	if at.distance_to(press) > 2.0: _drag.moved = true

	_drag.message = message
	#a plain click selects without leaving an empty undo step.
	if _drag.get("moved", false): canvas_edited.emit(id, values, final)

	overlay.queue_redraw()


# Arrow keys move the selection by a pixel, Shift by 8, as in Godot.
func _nudge2D(key: int, far: bool) -> bool:
	var node := Document.find(root, selected) if selected > 0 and not playing else {}

	if node.is_empty() or not (Document.is2D(str(node.type)) or Document.isControl(str(node.type))): return false

	var directions := {KEY_LEFT: Vector2.LEFT, KEY_RIGHT: Vector2.RIGHT, KEY_UP: Vector2.UP, KEY_DOWN: Vector2.DOWN}
	var step: Vector2 = directions[key] * (8.0 if far else 1.0)
	var p: Array = node.get("position", [0.0, 0.0])
	var position := Vector2(float(p[0]), float(p[1]))

	if Document.is2D(str(node.type)):
		var parent := Document.parentOf(root, selected)
		var t := Document.canvas_transform(root, int(parent.id)) if not parent.is_empty() else Transform2D.IDENTITY
		position = t.affine_inverse() * (t * position + step)
	else:
		position += step

	canvas_edited.emit(selected, {"position": [position.x, position.y]}, true)
	return true


func _drawCanvasRect(box: Rect2, color: Color, width: float):
	var a := canvasToArea(box.position)
	var b := canvasToArea(box.end)
	overlay.draw_rect(Rect2(a, b - a), color, false, width)


# Lines every 8, 16, 32... canvas pixels, at least 12 screen pixels apart; the axes through the origin.
func _drawGrid2D(rect: Rect2):
	var perPixel := canvas_zoom * rect.size.x / W
	var step := 8.0

	while step * perPixel < 12.0: step *= 2.0

	var topLeft := areaToCanvas(rect.position)
	var bottomRight := areaToCanvas(rect.end)
	var x := floorf(topLeft.x / step) * step

	while x <= bottomRight.x:
		var major := is_zero_approx(fmod(absf(x), step * 4.0))
		var at := canvasToArea(Vector2(x, 0)).x
		var color := Color(Style.AXIS[1], 0.5) if is_zero_approx(x) else Color(1, 1, 1, 0.09 if major else 0.04)
		overlay.draw_line(Vector2(at, rect.position.y), Vector2(at, rect.end.y), color)
		x += step

	var y := floorf(topLeft.y / step) * step

	while y <= bottomRight.y:
		var major := is_zero_approx(fmod(absf(y), step * 4.0))
		var at := canvasToArea(Vector2(0, y)).y
		var color := Color(Style.AXIS[0], 0.5) if is_zero_approx(y) else Color(1, 1, 1, 0.09 if major else 0.04)
		overlay.draw_line(Vector2(rect.position.x, at), Vector2(rect.end.x, at), color)
		y += step


func _orbit(relative: Vector2):
	yaw -= relative.x * ORBIT_SPEED
	pitch = clampf(pitch - relative.y * ORBIT_SPEED, -PI * 0.5 + 0.001, PI * 0.5 - 0.001)
	_updateView()


func _pan(relative: Vector2):
	var perPixel := distance / (_focal() * _pixelsPerUnit())
	var basis := editorBasis()
	pivot += basis.x * (-relative.x * perPixel) + basis.y * (relative.y * perPixel)
	_updateView()


func _zoom(factor: float):
	distance = clampf(distance * factor, 0.05, 2000.0)
	_updateView()


func _key(event: InputEventKey):
	if event.keycode == KEY_PAGEDOWN and not event.ctrl_pressed and not event.alt_pressed and _nav != Nav.FREELOOK:
		snapToFloor()
		area.accept_event()
		return

	#the arrows belong to the view: they move the selection (Alt+Up/Down lift and lower it), never the focus to another panel
	if event.keycode in [KEY_LEFT, KEY_RIGHT, KEY_UP, KEY_DOWN] and not event.ctrl_pressed and _nav != Nav.FREELOOK:
		_nudge3D(event.keycode, event.shift_pressed, event.alt_pressed)
		area.accept_event()
		return

	if event.echo: return

	if event.ctrl_pressed and event.keycode == KEY_D:
		duplicate_requested.emit()
	elif event.keycode == KEY_DELETE:
		delete_requested.emit()
	elif event.ctrl_pressed or event.alt_pressed or _nav == Nav.FREELOOK:
		return
	else:
		match event.keycode:
			KEY_Q: _setTool(Tool.SELECT)
			KEY_W: _setTool(Tool.MOVE)
			KEY_E: _setTool(Tool.ROTATE)
			KEY_R: _setTool(Tool.SCALE)
			KEY_T: _localButton.button_pressed = not _localButton.button_pressed
			KEY_Y: _snapButton.button_pressed = not _snapButton.button_pressed
			KEY_F: focusSelection()
			KEY_KP_7: _onViewMenu(1 if event.ctrl_pressed else 0)
			KEY_KP_1: _onViewMenu(3 if event.ctrl_pressed else 2)
			KEY_KP_3: _onViewMenu(5 if event.ctrl_pressed else 4)
			_: return

	area.accept_event()


func _click(at: Vector2):
	for icon in _gizmoIcons:
		if at.distance_to(icon.position) < 14.0:
			node_picked.emit(int(icon.id))
			return

	if bridge == null: return

	var rect := _imageRect()

	if not rect.has_point(at):
		node_picked.emit(-1)
		return

	var virtual := (at - rect.position) / (rect.size.x / W)
	var hit: int = bridge.pick(int(virtual.x), int(virtual.y))
	node_picked.emit(hit)


# A PNG dropped on a mesh textures it, like in Godot. OBJ models land where the cursor meets the floor (y = 0).
func _canDropFile(_at: Vector2, data: Variant) -> bool:
	if playing or not data is Dictionary or data.get("type") != "files": return false

	for file in data.get("files", []):
		if str(file).get_extension().to_lower() in ["png", "obj"]: return true

	return false


func _dropFile(at: Vector2, data: Variant):
	var rect := _imageRect()

	if bridge == null or not rect.has_point(at): return

	for file in data.files:
		if Document.importKind(str(file)) == "model":
			var hit = _planeHit(at, Vector3.ZERO, Vector3.UP)

			if hit == null or (hit - viewOrigin).length() > 200.0: hit = pivot

			model_dropped.emit(str(file), Vector3(snappedf(hit.x, 0.01), snappedf(hit.y, 0.01), snappedf(hit.z, 0.01)))
			return

	var virtual := (at - rect.position) / (rect.size.x / W)
	var hit: int = bridge.pick(int(virtual.x), int(virtual.y))

	if hit <= 0: return

	for file in data.files:
		if str(file).get_extension().to_lower() == "png":
			file_dropped.emit(hit, str(file))
			return

func _distanceToSegment(p: Vector2, a: Vector2, b: Vector2) -> float:
	var ab := b - a
	var t := clampf((p - a).dot(ab) / maxf(ab.length_squared(), 0.0001), 0, 1)
	return p.distance_to(a + ab * t)


func _pickAxis(at: Vector2) -> int:
	if selected <= 0 or tool == Tool.SELECT or previewCamera: return -1

	var node := Document.find(root, selected)

	if node.is_empty() or not Document.is3D(str(node.type)): return -1

	var t := Document.global_transform(root, selected)
	var best := -1
	var bestDistance := 9.0

	if tool == Tool.ROTATE:
		for axis in 3:
			var points := _ringPoints(t, axis)

			for i in 48:
				var a = project(points[i])
				var b = project(points[i + 1])

				if a == null or b == null: continue

				var d := _distanceToSegment(at, a, b)

				if d < bestDistance:
					bestDistance = d
					best = axis

		return best

	var length := GIZMO_PIXELS * _worldPerPixel(t.origin)
	var axes := _gizmoAxes(t, localSpace or tool == Tool.SCALE)
	var origin = project(t.origin)

	if origin == null: return -1

	for axis in 3:
		var tip = project(t.origin + axes[axis] * length)

		if tip == null: continue

		var d := _distanceToSegment(at, origin, tip)

		if d < bestDistance:
			bestDistance = d
			best = axis

	return best


# Parameter along the line (origin, axis) closest to the mouse ray.
func _axisParam(at: Vector2, origin: Vector3, axis: Vector3) -> Variant:
	var r := ray(at)
	var o: Vector3 = r[0]
	var d: Vector3 = r[1]
	var w0 := origin - o
	var b := axis.dot(d)
	var denominator := 1.0 - b * b

	if denominator < 0.0001: return null

	return (b * d.dot(w0) - axis.dot(w0)) / denominator


func _planeHit(at: Vector2, origin: Vector3, normal: Vector3) -> Variant:
	var r := ray(at)
	var denominator: float = normal.dot(r[1])

	if absf(denominator) < 0.0001: return null

	var t: float = normal.dot(origin - r[0]) / denominator

	if t < 0: return null

	return r[0] + r[1] * t


func _beginDrag(at: Vector2):
	var node := Document.find(root, selected)
	var global := Document.global_transform(root, selected)
	var parent := Document.parentOf(root, selected)
	var parentGlobal := Document.global_transform(root, int(parent.id)) if not parent.is_empty() and Document.is3D(str(parent.type)) else Transform3D.IDENTITY
	var axes := _gizmoAxes(global, localSpace or tool == Tool.SCALE)
	var axis: Vector3 = axes[_hoverAxis].normalized()
	_drag = {"axis": _hoverAxis, "dir": axis, "global": global, "parent": parentGlobal, "local": Document.localTransform(node),
		"scale": Vector3(node.scale[0], node.scale[1], node.scale[2])}

	if tool == Tool.ROTATE:
		var hit = _planeHit(at, global.origin, axis)

		if hit == null:
			_drag = {}
			return

		_drag.start = hit - global.origin
	else:
		var param = _axisParam(at, global.origin, axis)

		if param == null:
			_drag = {}
			return

		_drag.start = param

	_nav = Nav.GIZMO


func _updateDrag(at: Vector2):
	if _drag.is_empty(): return

	var global: Transform3D = _drag.global
	var axis: Vector3 = _drag.dir
	var result := global
	#holding Ctrl snaps, as in Godot
	var snapping := snap or Input.is_key_pressed(KEY_CTRL)

	if tool == Tool.MOVE:
		var param = _axisParam(at, global.origin, axis)

		if param == null: return

		var offset: float = param - _drag.start

		if snapping: offset = snappedf(offset, 0.5)

		result.origin = global.origin + axis * offset
	elif tool == Tool.ROTATE:
		var hit = _planeHit(at, global.origin, axis)

		if hit == null: return

		var v0: Vector3 = _drag.start
		var v1: Vector3 = hit - global.origin
		var angle := atan2(axis.dot(v0.cross(v1)), v0.dot(v1))

		if snapping: angle = snappedf(angle, deg_to_rad(15.0))

		result.basis = Basis(axis, angle) * global.basis
	elif tool == Tool.SCALE:
		var param = _axisParam(at, global.origin, axis)

		if param == null or absf(_drag.start) < 0.0001: return

		var ratio: float = param / _drag.start

		if snapping: ratio = snappedf(ratio, 0.1)

		var scale: Vector3 = _drag.scale
		var component: float = scale[_drag.axis] * ratio

		if absf(component) < 0.001: component = 0.001 * signf(component if component != 0 else 1.0)

		scale[_drag.axis] = component
		var local: Transform3D = _drag.local
		var rotation := local.basis.orthonormalized()
		transform_edited.emit(selected, Transform3D(rotation.scaled_local(scale), local.origin), false)
		return

	var local: Transform3D = _drag.parent.affine_inverse() * result
	transform_edited.emit(selected, local, false)


func _endDrag():
	_nav = Nav.NONE

	if _drag.is_empty(): return

	_drag = {}
	var node := Document.find(root, selected)

	if not node.is_empty(): transform_edited.emit(selected, Document.localTransform(node), true)

	overlay.queue_redraw()


# Godot's navigation gizmo, at the top right of the 3D view: the world axes as the camera sees them.
const NAV_RADIUS := 34.0


func _navCenter() -> Vector2:
	var rect := _imageRect()
	return rect.position + Vector2(rect.size.x - NAV_RADIUS - 12.0, NAV_RADIUS + 12.0)


func _onNavGizmo(at: Vector2) -> bool:
	return not mode_2d and not previewCamera and not root.is_empty() and at.distance_to(_navCenter()) < NAV_RADIUS + 10.0


# Screen offset and depth (towards the viewer is positive) of each axis end: +X, -X, +Y, -Y, +Z, -Z.
func _navAxes() -> Array:
	var out := []

	for i in 6:
		var direction := Vector3.ZERO
		direction[i >> 1] = 1.0 if i % 2 == 0 else -1.0
		var c := Vector3(viewBasis.x.dot(direction), viewBasis.y.dot(direction), viewBasis.z.dot(direction))
		out.append({"index": i, "offset": Vector2(c.x, -c.y) * NAV_RADIUS, "depth": c.z})

	return out


func _navAxisAt(at: Vector2) -> int:
	if not _onNavGizmo(at): return -1

	var best := -1
	var depth := -INF

	for axis in _navAxes():
		if at.distance_to(_navCenter() + axis.offset) < 9.0 and axis.depth > depth:
			best = axis.index
			depth = axis.depth

	return best


func _drawNavGizmo():
	if mode_2d or previewCamera or root.is_empty(): return

	overlay.draw_set_transform(-overlay.position)
	var center := _navCenter()

	if _hoverNav >= 0 or _navDrag or _onNavGizmo(area.get_local_mouse_position()):
		overlay.draw_circle(center, NAV_RADIUS + 10.0, Color(1, 1, 1, 0.08))

	var axes := _navAxes()
	axes.sort_custom(func(a, b): return a.depth < b.depth)
	var font := ThemeDB.fallback_font

	for axis in axes:
		var color: Color = Style.AXIS[int(axis.index) >> 1]
		var end: Vector2 = center + axis.offset
		var hovered: bool = axis.index == _hoverNav

		if axis.index % 2 == 0:
			overlay.draw_line(center, end, color, 2.0, true)
			overlay.draw_circle(end, 8.0, color.lightened(0.35) if hovered else color)
			var letter := "XYZ"[int(axis.index) >> 1]
			overlay.draw_string(font, end + Vector2(-4, 4), letter, HORIZONTAL_ALIGNMENT_LEFT, -1, 11, Color(0.08, 0.08, 0.1))
		else:
			overlay.draw_circle(end, 7.0, color.lightened(0.35) if hovered else color.darkened(0.45))


# Arrow keys move the selected 3D node with the Move tool, on the floor as the view faces it (the nearest world axes);
# Page Up/Down lift it. 0.1 m a press, 0.5 m with Snap, 1 m with Shift.
func _nudge3D(key: int, far: bool, vertical: bool = false) -> bool:
	var node := Document.find(root, selected) if selected > 0 and not playing and not previewCamera and tool == Tool.MOVE else {}

	if node.is_empty() or not Document.is3D(str(node.type)): return false

	var step := 1.0 if far else (0.5 if snap else 0.1)
	var direction := Vector3.ZERO

	if vertical and key in [KEY_UP, KEY_DOWN]: direction = Vector3.UP if key == KEY_UP else Vector3.DOWN
	else:
		var forward := -viewBasis.z

		#looking straight down: up on the screen is forward
		if Vector2(forward.x, forward.z).length() < 0.2: forward = viewBasis.y

		var right := _floorAxis(viewBasis.x)
		var ahead := _floorAxis(forward)
		direction = {KEY_LEFT: -right, KEY_RIGHT: right, KEY_UP: ahead, KEY_DOWN: -ahead}[key]

	var global := Document.global_transform(root, selected)
	global.origin += direction * step
	var parent := Document.parentOf(root, selected)
	var parentGlobal := Document.global_transform(root, int(parent.id)) if not parent.is_empty() and Document.is3D(str(parent.type)) else Transform3D.IDENTITY
	transform_edited.emit(selected, parentGlobal.affine_inverse() * global, true)
	return true


# Godot's Snap Object to Floor: the selection, with its children, drops (or rises, when sunk) onto the meshes under it.
func snapToFloor() -> bool:
	var node := Document.find(root, selected) if selected > 0 and not playing and bridge != null and not mode_2d else {}

	if node.is_empty() or not Document.is3D(str(node.type)):
		status_message.emit("Snap Object to Floor: select a 3D node first.")
		return false

	var drop = bridge.floor_drop(selected)

	if drop == null:
		status_message.emit("Snap Object to Floor: there is no mesh under %s." % node.name)
		return false

	var global := Document.global_transform(root, selected)
	global.origin.y += float(drop)
	var parent := Document.parentOf(root, selected)
	var parentGlobal := Document.global_transform(root, int(parent.id)) if not parent.is_empty() and Document.is3D(str(parent.type)) else Transform3D.IDENTITY
	transform_edited.emit(selected, parentGlobal.affine_inverse() * global, true)
	return true


func _floorAxis(v: Vector3) -> Vector3:
	if absf(v.x) >= absf(v.z): return Vector3(signf(v.x), 0, 0)

	return Vector3(0, 0, signf(v.z))
