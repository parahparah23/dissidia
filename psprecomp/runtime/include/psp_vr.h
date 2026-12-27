#pragma once
#include <chrono>
#include <cstdint>
#include <vector>
// Side-by-side stereo prototype (issue #132, docs/VR.md). Off unless PSPRECOMP_VR_SBS is set.
// Everything here is applied to clip-space positions at draw time: nothing is written back to guest memory.

namespace psp_vr {

enum class Mode { Off = 0, GameCamera = 1, Arena = 2, Window = 3 };   // PSPRECOMP_VR_SBS (1, 2); Window: headset only, the game's picture in 3D on the flat panel's place
enum class Kind {
    Screen,   // full-screen passes (glow, fades, blur chain): the same in each eye's own picture
    Panel,    // HUD, menus, videos: a flat panel in front of the viewer
    Scene,    // the 3D world
    Tag,      // 2D that belongs to a fighter (lock-on ring, damage numbers): stands in the world at that fighter, facing the viewer
    Shot,     // 3D that the game stages in front of its own camera (a summon's effects): seen from there, in front of the viewer
    ShotFlat, // 2D of the same shot (the summon's creature): at the depth of those effects
    Edges,    // the dark edges of the view (edge_mesh)
    Skip,     // not drawn (lens flares: they only make sense on a flat picture)
};

struct Config {
    float ipd = 0.064f;          // metres (the game's unit is about one metre: a fighter is ~1.7)
    float screen_dist = 6.0f;    // distance with no left / right offset; monitor viewing only, <= 0 = parallel (a headset)
    float panel_dist = 4.0f;     // distance of the flat panel
    float panel_fill = 0.85f;    // its size, as a part of the picture
    float world_scale = 1.0f;    // arena view: 0.1 = a tabletop
    float head[5] = {};          // test pose: yaw, pitch (degrees), x, y, z (metres)
};

// One eye as OpenXR gives it: where it is in the player's room (metres, y up, -z ahead) and how far it sees.
struct Eye { float pos[3] = {0, 0, 0}, quat[4] = {0, 0, 0, 1}, fov[4] = {-0.8f, 0.8f, 0.8f, -0.8f}; };   // quat x y z w; angles left right up down
struct Eyes { Eye eye[2]; bool valid = false, burst = false, split = false, layers = false, window = false; };   // burst: an EX Burst or another scene the game films (set_burst), seen from a place in it; split: the fight HUD's parts float on their own; layers: a menu in depth steps; window: Mode::Window

Mode mode();                     // PSPRECOMP_VR_SBS, or the headset's view (toggle_view)
/// A headset is connected (psp_xr.cpp): its eyes replace the made-up ones and both views keep the horizon level.
void start_headset(Mode first);
void stop_headset();             // no headset any more: a flat screen
bool headset_wanted();           // PSPRECOMP_XR=1 (Settings > Display > VR > VR Headset), and none was missed (no_headset)
/// The start-up found no headset, and why: the game goes on as without one. headset_missing: that reason, empty = none was missed.
void no_headset(const char* why);
const char* headset_missing();
bool headset();
/// Is a headset connected that a start with VR on would use? Asks the active headset software, never starts it. May take a moment: not on the
/// game's or the drawing thread. PC builds with the headset output only (vk/psp_xr.cpp).
bool headset_present();
void set_view(Mode m);           // any thread
void toggle_view();
/// The headset's picture rates (Hz, rounded); none when it does not say. psp_xr.cpp reports them once and asks for the wanted one.
void report_rates(const float* hz, int n);
int next_rate(int from, int dir);   // the next supported rate up (dir > 0) or down; `from` itself at the end of the list, 0 without a list
int rate();                      // the wanted rate, else what the headset runs at; 0 = not known
void set_rate(int hz);           // any thread; a rate the headset does not have is left out
int shown_rate();                // what the headset runs at, whatever was asked for; 0 = not known
int wanted_rate();               // 0 = the headset's own choice
void report_rate(float hz);      // what it runs at
/// Settings > Display > VR > Comfort; the numbers are those of settings.ini (Off and On were 0 and 1). Full (default): in view 1 the player's
/// place rests and steps in the dark, and the edges of both views darken while the player is moved. Edges: only the second. Off: neither.
enum class Comfort { Off = 0, Full = 1, Edges = 2 };
void set_comfort(Comfort c);
Comfort comfort();
float edges();                   // how dark the edges of the view are now (0 = not at all, 1 = fast movement)
void dim_flash(uint8_t rgba[4]); // a full-screen colour over a fight: white becomes a dim grey unless comfort is off; dark and strong colours stay
void set_foveation(int level);    // away from the middle of the view the world is coloured more coarsely: 0 off (default), 1 low, 2 high (vkgl::set_foveation)
int foveation();
/// Space warp: the game draws half of the headset's pictures, the headset makes the others from how things move (vk/vkgl_core.cpp).
/// Without a choice of the player's: on a standalone headset from 90 Hz, where a fight of six has no time for every picture.
constexpr bool space_warp_default(bool standalone, int hz) { return standalone && hz >= 90; }
void set_space_warp(bool on);
bool space_warp();
void note_warp();                // a picture went to the headset with its motion
bool warping();                  // within the last second: a cut or a fade skips only a few pictures
void set_menus_3d(bool on);      // menus that divide well stand in a few depth steps (default), or are flat like all others
bool menus_3d();
void recenter();                 // any thread; view 2: back behind the fighter at the normal distance (its turn and distance by hand are dropped)
/// No person moves their head that fast: the headset has corrected its place in the room. dt: seconds between the two.
bool head_jumped(const Eye& a, const Eye& b, double dt);
/// Is the head (place, orientation x y z w) more than 30 degrees or half a metre from forward? at, turn: its place and level heading.
bool forward_off(const float head[3], const float quat[4], float at[3], float turn[4]);
void set_eyes(const Eyes& e);    // the poses for everything drawn from now on
const Eyes& eyes_now();
void show(const Eyes& e);        // the poses the picture being shown was drawn with (its layer is submitted with them)
const Eyes& eyes_shown();
void panel_metres(float* w, float* h);   // size of the flat panel in the player's room
/// Arena view: turn around the fight (degrees), move nearer (< 1) or further.
void orbit(float degrees, float distance);
/// Every pad (event thread): the right stick, x right and y up (-1..1). True: view 2 takes it, in steps, and the game must not see it.
bool arena_stick(float x, float y);
/// Arena view: how far the viewer looks to the right of the game's camera (radians), for the left stick of every pad.
float stick_turn();
/// Headset, view 2: the fight is seen from outside, not from the game's camera.
bool arena();
/// View 2: the heading the player looks along (radians; 0 = -z, to the left is more).
float view_heading();
/// Setting: in view 2 attacks and dodges take their direction from what the player sees. Off: the stick is only turned with the view.
void set_own_directions(bool on);
bool own_directions();
/// The world direction (length 1) a stick push (x right, y down) means to somebody looking along heading. attack: to the side counts as slightly backwards.
void meant_direction(float heading, float rx, float ry, bool attack, float* x, float* z);
/// View 2, locked on: how far the opponent stands to the right of where the game's camera looks (radians, as stick_turn; from the player's fighter).
bool attack_turn(float* radians);
/// The stick (x right, y down) for an attack: the player's up is towards the opponent and their down away from him, wherever he stands. (x, y) is already
/// turned for walking; it stays if it says the same.
void attack_stick(float radians, float raw_x, float raw_y, float* x, float* y);
/// The game module, every step of a fight: the player's fighter and its lock-on target (null: none; target: any number that tells targets apart).
/// busy: the fighter is in a move of its own (attack, dodge): some take a direction on the way, so the view does not turn until it is over.
/// choosing: the player is still tapping through the targets: the view waits for the one they end on.
void set_duel(const float me[3], const float* foe, unsigned target, bool busy = false, bool choosing = false);
bool in_move();                   // the last set_duel said busy
void end_duel();   // the game module: the camera runs without a player's fighter to follow. Silence alone does not end it: a summon or the pause menu holds the game's camera for seconds
bool lock_target(float pos[3]);   // the middle of the lock-on target
void begin_picture();             // the next picture starts (render thread)
void set_menu(bool open);         // the game module: a menu is open over the fight (pause)
void set_hud_split(bool on);      // the game module: only the normal fight HUD is up, so its parts may be placed on their own
bool hud_split();                 // and they are
void set_flat(bool on);           // the game module: show the game's ordinary flat picture on the panel (pause menu)
bool flat();
/// The game module: the game shows a scene filmed by its own camera (an EX Burst, the lines before a fight, the end of one). In both
/// views the player then stands in that scene, near the fighter the shot is of.
/// window: views 1 and 2 show the 3D window (an EX Burst: its camera work and tricks are made for the game's own picture; the
/// close-up of a tag-in, which comes without `on`).
void set_burst(bool on, bool window = false);
bool burst();
/// The game module, every step of such a scene outside a burst: where the fighters stand (their feet) and how high the floor is there.
/// The player's eyes are never less than kEyes above it. None: a burst, the places are taken from what is drawn.
struct Man { float pos[3], floor; };
constexpr int kMen = 14;                                      // two fighters and ten more of a tag team, and some to spare
void set_men(const Man* m, int n);
/// Who speaks in such a scene: the player sits in front of him. fwd: his facing (x, z). id 0: nobody known, the shot decides.
/// clear: how much of the way from his chest to each seat (seat_before) the stage leaves free, 1 = all of it.
constexpr int kSeats = 9;
struct Speaker { unsigned id = 0; float pos[3] = {}, fwd[2] = {}, height = 0, clear[kSeats] = {1, 1, 1, 1, 1, 1, 1, 1, 1}; };
void seat_before(const Speaker& s, int i, float eye[3]);   // the i-th place to try, best first
void set_speaker(const Speaker& s);
constexpr float kEyes = 1.2f;
bool floor_at(float x, float z, float* y);   // the floor under the fighter within 3 m of there, in such a scene
float fade();                     // how bright the scene is shown (1 = normal): it goes dark for a moment while the viewer changes place
/// Headset: a sphere in the game camera's space is seen by at least one eye.
bool sphere_visible(const float centre[3], float radius);
/// Recording for replay: the pictures made from it are seen a little later. rebase_camera: the viewer stays where the last picture had them, the scene is given
/// with this camera from now on. slack: what sphere_visible lets the head turn meanwhile (tangent of the angle; 0: nothing). false: the game's camera went elsewhere, now or in the last 0.3 s.
bool rebase_camera(const float view43[12]);
/// What a recording was made for (the viewer's place, who speaks): asked at its camera, given back with every picture made from it. A new speaker's seat waits for
/// the first recording that has its view; after any other change of place the scene stays dark until then.
struct Made { unsigned seat = 0, speaker = 0; bool all = true; };
Made made();
void show_made(const Made&);
void set_cull_slack(float slack);
// Views 1 (at rest) and 2 stand where the game's camera does not: where the player's eyes are in the world and the chests of his fighter and of
// the target (without one: his fighter's again), for the fade of walls between them. view: the game camera's 4x3 view matrix (GE layout). false: the picture is the game camera's, or nobody to look at.
bool sight(const float view[12], float eye[3], float chest[3], float foe[3]);
/// Kind::Tag: the fighter's place in the game's picture (-1..1) and its depth there (clip w).
void tag_matrix(int eye, const float proj[16], float x, float y, float w, float out[16], const float* anchor = nullptr);   // anchor: the point of the 2D that goes there (null: x, y)
/// The fight HUD floats around the player and follows slowly when they turn: where a part at these angles (degrees, yaw
/// left and pitch up positive) and distance goes in the room.
void hud_place(float yaw, float pitch, float dist, float pos[3], float quat[4]);
struct MarkVertex { float x, y, z; uint32_t rgba; };
/// One part of the fight HUD: the game draws it in the rectangle x, y, w, h of its picture (PSP pixels). In the room it is on a surface
/// at (yaw, pitch, dist) that has the picture's point cx, cy in its middle and `size` metres per pixel, `lift` metres nearer than that
/// surface. Parts of one surface keep their places to each other. Part 0 is the whole picture: whatever belongs to no other part.
/// room: a layer of a menu instead. It stands upright in the room before the flat panel, nearer by the share `lift` of the panel's distance, and so
/// much smaller that from the middle the menu looks as when it is flat (yaw, pitch, dist and size are not used). These come last, the farthest first.
/// room 2: a piece of a menu that is taken apart, with a place of its own (Room::piece[piece]).
/// ink: a drawing on white paper: the white becomes see-through. twin: the part that holds its mirror image in the water, fading out downwards (0: none).
/// follow: subtitles and names: as far away as the nearest fighter ahead (text_distance), so that the eyes need not refocus between the two. As large to the eye as at `dist`.
struct HudPart { short x, y, w, h; float yaw, pitch, dist, cx, cy, size, lift; unsigned char room = 0; signed char piece = 0; bool ink = false; unsigned char twin = 0; bool follow = false; short window_y = 0; };   // window_y: the row it stands at around the 3D window instead of y (0: y)
/// A rectangle of the game module's own wide layer (kLayerWide x 272) that belongs to a HUD part: from (from, y) of the layer to x, y of the game's picture.
struct LayerPiece { short from, x, y, w, h, part; };
constexpr int kLayerWide = 960;
void set_layer_pieces(const LayerPiece* p, int n);   // those with something in them; none: the layer is an ordinary flat picture
std::vector<LayerPiece> layer_pieces();
void set_hud_parts(const HudPart* p, int n);   // the game module, once at start; part 0 first
int hud_parts();
const HudPart& hud_part(int i);
void hud_cell(int i, int* x, int* y);          // where part i is in the HUD's picture (480 wide, hud_rows() high; y from the top)
/// Settings > Display > VR > HUD Size / HUD Distance (percent, 100 = as the game module made them). A bigger HUD also moves outwards, so that the
/// middle of the view stays free; further away it looks as big as before.
void set_hud_size(int percent);
int hud_size();
void set_hud_distance(int percent);
int hud_distance();
/// Metres to the text: a little before the nearest of these men (their places in the player's room) that stands ahead; `now` moves there softly, at once at a cut.
double text_distance(double now, const double (*men)[3], int n, double rest, double dt);
HudPart hud_sized(HudPart p);                  // the part as these two settings make it (hud_part_place does this itself)
int hud_rows();                                // of the picture being drawn: a menu's layers have a picture of their own
int menu_layer0();                             // the first part that is a menu's layer
/// The game module, at every picture: the menu it draws now is one whose sheets have marks for these layers. Without a call for half a second: flat.
/// at_panel: the layer that stands at the flat panel's place (our own menu rows are drawn there); those before it stand farther away.
void set_menu_layers(bool on, int at_panel = 0);
/// A place around the player instead of the dark, behind a menu taken apart. The game module says so at every picture (set_room); fn fills it in for every
/// picture shown, on the render thread. Metres in the player's room: y up, -z ahead, the head near 0,0,0.
struct Piece { float pos[3] = {0, 0, -4}, yaw = 0, pitch = 0, width = 1, depth = 0; };   // the part's middle; degrees; metres across; depth: it is as thick as that
struct Room {
    const char* sky = nullptr;         // fragment shader: in vec3 v_dir; uniform vec4 u_eye (its place, w: light), u_p[4] (param); out vec4 o_color
    float light = 1, param[4][4] = {};
    std::vector<MarkVertex> mesh;      // over it, in this order
    Piece piece[8]; int fade = -1;     // fade: the part that takes the game's full-screen fades
    int panel = -1;                    // the part whose plane the flat panel lies in, pixel on pixel: our own rows are drawn there. Not behind a dialog
};
using RoomFn = void (*)(Room&);
void set_room(RoomFn fn);
const Room* room_frame(bool hold);     // for the picture shown now, null: none. It goes dark in half a second when it is no longer set; hold: not now
bool room_panel(float pos[3], float quat[4], float size[2]);   // where Room::panel puts the flat panel; false: at its own place
void room_away();                  // a fight is shown now: the room is gone at once, or the fight would keep its light and miss the fades
int room_fade();                       // Room::fade
const Room* room_shown();              // the one of the last room_frame
void room_matrix(int eye, float out[16]);   // the player's room -> this eye's picture (eyes_shown)
void no_menu_layers();                         // a menu's picture has a 3D model in it, the layers have no depth: flat for a second
void hud_part_place(const HudPart& p, float pos[3], float quat[4], float size[2]);
/// Points of the world that 2D can stand at (the game module, every step): a draw with mark kHudSpot + i stands at point i, with the
/// pixel ax, ay of the game's picture exactly there.
constexpr unsigned kHudSpot = 0x100;
constexpr unsigned kLeaveOut = 0x400;   // not drawn, in a menu that is taken apart (its backdrop, when there is a Room)
constexpr unsigned kShot = 0x200;   // a draw with this mark is Kind::Shot (3D) or ShotFlat (2D)
void set_hud_spot(int i, const float pos[3], float ax, float ay);
bool hud_spot(int i, float pos[3], float anchor[2]);
struct LinePoint { float pos[3], w; uint32_t rgba; };   // w: its width there, 1 = the line's own
/// Solid marks in the world, facing the viewer: a damage number, or (number < 0) the lock-on ring (ge_draw_set_lock_ring_look has its shape). The game module says all of them for
/// every picture; size: metres high, but at least `angle` times the distance to the viewer.
struct WorldMark {
    float pos[3]; int number; float size, angle, alpha;
    std::vector<MarkVertex> mesh{};   // not empty: a shape of the game module's own instead (then size and angle are of one unit of it), in every view
    bool upright = false;             // it only turns around the vertical, so x and z lie on the floor
    bool keep = false;                // Mode::Window: at the window's edge when its place is outside
    int tone = 0;                     // a number's colour: 0 white, 1 red, 2 green
    std::vector<LinePoint> line{};    // not empty: a line through these places in the world (pos: 0, 0, 0). size: metres from its middle to its side; angle: how far (times the distance) that side fades out
    bool solid() const { return number >= 0 && mesh.empty() && line.empty(); }   // a damage number: a little nearer than its place, hidden by what is nearer still
};
/// seq: the picture they are for (GeInterpTag::seq of its display list); asked for by the same number, or the newest ones when there are none.
void set_world_marks(const WorldMark* m, int n, uint32_t seq = 0);
std::vector<WorldMark> world_marks(uint32_t seq = 0);
void mark_mesh(const WorldMark& m, std::vector<MarkVertex>& triangles);
void line_mesh(const WorldMark& m, const float viewer[3], std::vector<MarkVertex>& triangles);   // added to them, in places of the world
/// The inside of outlines (even-odd, x and y as they are), without corners that move them by less than `coarse`; no colour yet.
void mark_shape(std::vector<std::vector<std::pair<float, float>>> loops, float coarse, std::vector<MarkVertex>& triangles);
/// The same digits flat, for a mesh: x their middle, y their foot. Colours 0..1, at the top and the foot.
void mark_number(int number, float x, float y, float high, const float top[3], const float low[3], float alpha, std::vector<MarkVertex>& triangles);
/// The dark ring around the view for this strength (edges()): x and y are tangents of the angle from straight ahead, the same for both eyes.
void edge_mesh(float strength, std::vector<MarkVertex>& triangles);
/// Kind::Shot (flat: ShotFlat). proj: the draw's own projection, for 2D the scene's.
void shot_matrix(int eye, bool flat, const float proj[16], float out[16]);
void set_shot_depth(double m);   // how far before the game's camera such effects stand
/// Mode::Window: the panel is a window into the scene, seen from where this eye is in the room. What is `plane` metres before the game's camera
/// lies in the window, the farthest things as far behind it as the eyes can follow without strain. Scene: takes (clip x, clip y, 1, clip w).
/// Otherwise 2D, moved to the depth `w` (clip w; 0: in the window itself).
void window_matrix(const float eye[2], double plane, const float proj[16], float out[16]);
/// vp: as in eye_matrix; null: covers the whole window whatever its shape.
void window_matrix_2d(const float eye[2], double plane, float w, const float vp[4], float out[16]);
/// Settings > Display > VR > Screen Width / Height (percent of the menus' panel). The shorter side decides how big things are; the longer one shows more of the scene.
void set_window_size(int w, int h);
int window_width();
int window_height();
void window_zoom(float z[2]);
void window_metres(float* w, float* h);
/// Settings > Display > VR > HUD in the 3D window: on, its parts are under and above the window (flat, but for the numbers), off, all is in it as in the game.
void set_hud_around(bool on);
bool hud_around();
void window_place(int eye, float at[2]);   // where this eye is, from the window's middle, as a part of half the window's size
double window_plane();
bool mark_matrix(int eye, const float view43[12], const float proj[16], const WorldMark& m, float out[16]);   // false: right at the viewer or behind; view43: the camera the scene was drawn with
constexpr int kTallness = 2;      // headset: rows per PSP row, as a multiple of the render scale (an eye's picture is nearly square)
inline int tallness();
bool menu_open();
bool scene_drawn();              // a fight was drawn in the last half second
const Config& config();
inline int eyes() { return mode() == Mode::Off ? 1 : 2; }
inline int tallness() { return headset() ? kTallness : 1; }
inline int window_eyes() { return headset() ? 1 : eyes(); }   // pictures in the window; with a headset the "window" is the flat panel

/// Head pose for the display list about to be drawn (PSPRECOMP_VR_HEAD, PSPRECOMP_VR_HEAD_SWAY).
void begin_list();

/// The main camera of this frame and what the fighters cover, both in world space.
void set_camera(const float view43[12]);
void note_fighter(const float pos[3]);

/// Matrix that takes this draw's clip-space position to eye 0 (left) / 1 (right). proj: the draw's own projection
/// (Scene only). vp: where the draw's viewport lies in the picture, {scale x, offset x, scale y, offset y} (Panel only).
/// sheet (Scene only): the middle, in the game camera's space, of a flat effect that faces that camera: turned to face the viewer instead.
/// Scene: a 3D sprite, four corners (x, y, z after the perspective divide, all at clip w `w`) -> clip space again, turned to face the viewer.
void stand_sprite(const float proj[16], float w, float* const corner[4]);
void eye_matrix(Kind kind, int eye, const float proj[16], const float vp[4], float out[16], const float* sheet = nullptr);

/// The viewer's head as an ordinary camera (view 4x3, proj 4x4, column-major) from the two eyes' world -> clip matrices world[eye][row][column], and for each eye the
/// matrix from that camera's clip space to the eye's half of a picture with both side by side. pos: the eyes in the world. false: no such place.
bool head_camera(const double world[2][4][4], float view[12], float proj[16], float m[2][16], float pos[2][3]);

/// One eye as an ordinary camera standing where the eye is (its clip space is the eye's own), from its world -> clip matrix [row][column].
bool eye_camera(const double world[4][4], float view[12], float proj[16]);

std::chrono::steady_clock::time_point clock_now();   // what everything here goes by
void test_clock(int ms);   // tests: from the first call on that clock stands still and only these calls move it

// --- pure maths, column-major, for the tests ---
void mul(const double a[16], const double b[16], double out[16]);
bool invert(const double m[16], double out[16]);
// scene_matrix takes (clip x, clip y, 1, clip w), panel_matrix the draw's own clip position.
void scene_matrix(const Config& c, int eye, const double head[16], const double* stage_from_view, const float proj[16], float out[16], const float* sheet = nullptr);
bool sheet_turn(const double stage_from_view[16], const double viewer[3], const float at[3], double out[16]);   // game camera space -> itself; viewer: in stage space
void panel_matrix(const Config& c, int eye, const double head[16], const float vp[4], float out[16]);
void head_matrix(const float pose[5], double out[16]);   // viewer space -> head space
void headset_matrix(const Eye& e, double scale, const float proj[16], double out[16]);   // room -> this eye's clip space

}  // namespace psp_vr
