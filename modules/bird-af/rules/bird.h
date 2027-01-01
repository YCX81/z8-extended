/* SPDX-License-Identifier: GPL-3.0-only */

#ifndef BIRD_H
#define BIRD_H

#define BIRD_INVALID 0x7FFFFFFF

struct bird_point { double x, y; };
struct bird_box { double x0, y0, x1, y1; };

struct bird_hit { int cls, out; double score; struct bird_box b; double blur; };

#ifndef BIRD_ROOM
#define BIRD_ROOM 48
#endif
enum { BIRD_POOL = BIRD_ROOM, BIRD_RESTS = 16 };
enum { BIRD_AUTO, BIRD_3D, BIRD_WIDE };
enum { BIRD_ANY, BIRD_OPEN, BIRD_PICKED };
enum { BIRD_BODY, BIRD_HEAD, BIRD_EYE_R, BIRD_EYE_L, BIRD_PARTS };

struct bird_thing {
    struct bird_box b, head, eye_box;
    double score, top;
    double w, h;
    struct bird_point v;
    double xx, xv, vv, stir;
    double zoom;
    double looks, rate;
    unsigned int seen, taken, born, known;
    double seen_at;
    struct bird_point skull;
    double says, eye_score;
    double eye_sum;
    double blur, disk;
    int mark, serial, id;
    unsigned int headed, turned, told, clear, looked;
    int hits, miss, asks, visits, rates, yes, dark;
    signed char live;
    signed char cls, cut, certain, followed, has_head, eye, eye_on, gaze, was, plain, beside;
};

enum { BIRD_CAMERA_WAY = 16, BIRD_SEEN = 16, OF_AN_ANSWER = 2 };
struct bird_camera_way { int n; unsigned int ms[BIRD_CAMERA_WAY]; unsigned char known[BIRD_CAMERA_WAY]; struct bird_point at[BIRD_CAMERA_WAY], v; };
struct bird_seen { unsigned int ms, from; struct bird_point at; double errs; };
struct bird_state { unsigned int ms; struct bird_point at, v, a; double xx, xv, vv; };
struct bird_when { double ms, left, back, on; };
struct bird_row { unsigned int ms, from; double errs, l[BIRD_SEEN]; struct bird_when t[2]; };
struct bird_solved { unsigned int then; int n; double push, fast; struct bird_row row[BIRD_SEEN]; };
struct bird_course { int of, n, headed, more; double push, fast; struct bird_seen seen[BIRD_SEEN]; struct bird_solved so; struct bird_state is; struct bird_point skull, placed; };
struct bird_part { double x, y, w, h, score; int on; };
struct bird_view { double x, y, width, across, down; };
struct bird_window { struct bird_point at; double zoom; };
struct bird_look { struct bird_view win; struct bird_point at; double about; int kind, target, serial; };
struct bird_try { struct bird_box b; int on, serial, id, there; double sum; };
struct bird_rest { struct bird_box b; double sum; };
struct bird_pace { unsigned int last; double each; };

enum { BIRD_NET_TAG = 0x31464142, BIRD_NET_VERSION = 3, BIRD_NET_PARTS = 6, BIRD_NET_READ = 11, BIRD_NET_AT = 0x200 };
struct bird_net_part { unsigned int in, out, in_row, in_plane, out_row, out_plane, source, planes; };
struct bird_net_out { unsigned int at, row, plane; unsigned short w, h, channels, anchors, step, spare; float scale; };
struct bird_net {
    unsigned int tag, version, finder, room;
    short keep[2][6];
    short first[6];
    short finder_says[4];
    short examiner_says[5];
    unsigned short w, h, parts, way;
    struct bird_net_out fine, coarse;
    struct bird_net_part part[BIRD_NET_PARTS];
};

struct bird_stand { struct bird_point at; double errs, across; unsigned int ms; int of; };

struct bird {
    struct bird_view win;
    double ask[2];
    int how, t;
    int corner, tile, idle, made;
    int obj, main;
    unsigned int ms, before, taken, leapt, doubted, answered, untold, leap_at;
    int tells, strange, pick, sighted;
    struct bird_point sight;
    struct bird_box leap;
    int ncand, nrest, rested;
    struct bird_look look;
    struct bird_try tried;
    struct bird_part part[BIRD_PARTS];
    struct bird_rest rest[BIRD_RESTS];
    signed char cand[BIRD_POOL];
    struct bird_thing pool[BIRD_POOL];
    struct bird_camera_way turn;
    struct bird_course way;
    unsigned int panned;
    struct bird_point pans, flies;
    struct bird_stand stood;
    struct bird_point claim;
    int claims;
    unsigned int manned, crowd;
    double swift, leaps, waits;
    struct bird_pace finder, examiner;
    struct bird_box frame;
    struct bird_point point, cells, cell;
    int area, held, fast, ids;
    double keep[2][6], first[6], finder_says[4], examiner_says[4];
};

struct bird_plane { const unsigned char *y; int w, h, stride; };
struct bird_area { int x0, y0, x1, y1, every; };
struct bird_origin { int x, y; };

enum { OWN_PX = 576, OWN_ROWS = 384, PATCH = 24, SMALL = 8, WIDE = 20, WIDEST = 8, COARSEST = 12, SPAN = PATCH + 2 * (3 * WIDE + 3), PLANE_MOST = SPAN * WIDEST, CROP = 96, DENSE = 3, THINNEST = 16 };
struct bird_crop { unsigned int ms; int pitch, w, h; struct bird_origin from; };
struct bird_piece { unsigned char t[PATCH * PATCH]; int pitch; struct bird_origin from; struct bird_point at; };
struct bird_patch { unsigned char small[SMALL * SMALL], area[SPAN * SPAN + 16], coarse[(SMALL + 2 * WIDE) * (SMALL + 2 * WIDE) + 16]; float like[2 * WIDE + 1][2 * WIDE + 4], doubts[2 * WIDE + 1][2 * WIDE + 4]; };

enum { ACROSS = 288, DOWN = 96, FLOORS = 8, LANES = 9, SCENE_ROWS = OWN_ROWS / DOWN };
struct bird_scene { unsigned int ms; unsigned short across[FLOORS][ACROSS], down[LANES][DOWN]; };

enum { SENSOR_W = 8256, SENSOR_H = 5504, CELL_W = 256, CELL_H = 288 };
#define CELL_PLAIN ((struct bird_point){ CELL_W / (double)SENSOR_W, CELL_H / (double)SENSOR_H })
enum { CELLS_X = 29, CELLS_Y = 17, CELLS = CELLS_X * CELLS_Y, LINES = 4, STRIPS = 3, ROWS = STRIPS * CELLS_Y, PLACES = STRIPS * CELLS, POOLED = 3 };

struct bird_cells { int first, step, strip; int d[CELLS]; unsigned char rank[CELLS + 3]; };
struct bird_line { float d, errs; };
struct bird_span { int x0, y0, x1, y1; };
struct bird_near { double d; float in, part, errs; unsigned char x, y, out, beside; };
struct bird_map { struct bird_cells at; struct bird_span span; struct bird_box b, aim, inner; double small, move; int n; struct bird_near near[CELLS]; float errs[CELLS + 1]; };
struct bird_cell { double d, in, out, per; };
struct bird_way { double x, v, xx, xv, vv; };
enum { BIRD_SITS, BIRD_FLIES, BIRD_TURNS, BIRD_WAYS };
struct bird_reach { double near, far; };
enum { BIRD_SPOTS = 8 };
struct bird_spot { double at, blur, n; };
struct bird_sharp { unsigned int ms; int best, last; double errs, known; struct bird_reach can; struct bird_spot spot[BIRD_SPOTS]; };
enum { BIRD_BESIDE = 1, BIRD_BLANK_BESIDE = 2 };
struct bird_read { int d, rough, passed; double spread, blind; int centre; };
struct bird_told { double d, ms; int rough; };
struct bird_manner { int fast, sure, looked, covered, own; double wait, swing, across; };

struct bird_focus {
    int of, by, k, maps, known, started, young, doubts, against;
    struct bird_manner as;
    struct bird_reach can, bare;
    int barred;
    double gate, more, pace, luck, strays, weighed;
    double sharp, still, large, extends;
    double size, steep, bow;
    struct bird_point aim;
    double noise, said, rough[2];
    struct bird_told told[2];
    int source, heard, triples[2];
    struct bird_read read;
    double seen, apart;
    double shape[3][4];
    double t;
    struct bird_way is, other;
    double since;
    int itself, flies, gaps;
    double off;
    struct bird_way way[BIRD_WAYS];
    double likely[BIRD_WAYS];
    double met, centred, flew, held;
    int side;
    double from, left;
    struct bird_map map[POOLED];
    struct bird_map *last;
    struct bird_line lines[CELLS][LINES];
    double pair[CELLS];
    long key[CELLS];
    struct bird_near unsorted[CELLS];
    struct bird_cell pool[POOLED * CELLS + 1], cell[PLACES + POOLED];
    double bend[STRIPS + 1][3];
    unsigned int open[STRIPS + ROWS + STRIPS + 1], bird[ROWS + 1];
    short line[PLACES];
};

enum { BIRD_MISSED, BIRD_PASSED, BIRD_ZOOMS, BIRD_HEARD };
enum { BIRD_CLAIMS = 8 };
struct bird_claim { double x, errs; };
struct bird_ends { double low, high; int known, set; };
enum { BIRD_SEARCH_OFF, BIRD_SEARCH_OUT, BIRD_SEARCH_ACROSS, BIRD_SEARCH_OVER };
struct bird_search {
    double each, heard, order;
    int phase, run, times, slower, claims, once, whole;
    double way, side, first, begun, back, at, was, stood, trusts;
    struct bird_claim claim[BIRD_CLAIMS];
};

void bird_start(struct bird *s, const struct bird_net *net, int area);
void bird_again(struct bird *s);
int bird_stays(const struct bird *s);
int bird_picks(struct bird *s, int held, unsigned int ms);
void bird_marked(struct bird *s, unsigned int ms);
int bird_pointed(const struct bird *s);
void bird_known(struct bird *s, struct bird_point at, struct bird_point by, double errs, int head, unsigned int ms);
int bird_in_sight(const struct bird *s);
int bird_proven(const struct bird *s);
struct bird_window bird_window(struct bird *s);
struct bird_point bird_speed(const struct bird *s);
struct bird_point bird_ahead(const struct bird *s, unsigned int from, unsigned int to);
void bird_goes(struct bird *s, int followed, struct bird_point way);
void bird_moves(struct bird *s, struct bird_point off, double errs, double way_ms, unsigned int ms);
double bird_reach(const struct bird *s, double way_ms);
void bird_pans(struct bird *s, struct bird_point by, unsigned int known, double way_ms, unsigned int ms);
int bird_flies(const struct bird *s);
double bird_across(struct bird *s, unsigned int ms);
int bird_sets_off(const struct bird *s);
int bird_covered(const struct bird *s, unsigned int ms);
int bird_on_course(const struct bird *s);
int bird_placed(const struct bird *s, unsigned int ms);
struct bird_point bird_on(const struct bird *s, unsigned int ms);
struct bird_point bird_centre(const struct bird *s, unsigned int ms);
int bird_turned(const struct bird *s, unsigned int from, unsigned int to, struct bird_point *at);
double bird_strays(const struct bird *s, unsigned int ms);
double bird_slips(const struct bird *s, unsigned int from, unsigned int ms);
void bird_tracked(struct bird *s, unsigned int from, unsigned int ms, struct bird_point by, double errs);
int bird_step(struct bird *s, struct bird_view win, struct bird_hit *d, int n, unsigned int ms, unsigned int taken);
int bird_aim(struct bird *s);
int bird_between(struct bird *s, unsigned int ms);
int bird_answer(struct bird *s, struct bird_hit *d, int n, unsigned int ms, unsigned int taken);
const struct bird_try *bird_trial(struct bird *s, int there, int barren);
int bird_in_area(const struct bird *s, struct bird_box b);
double bird_blur(const struct bird *s);
double bird_lasts(const struct bird *s);
const struct bird_thing *bird_held(const struct bird *s);

struct bird_area bird_cut_area(struct bird_point at, double size);
struct bird_area bird_piece_area(const struct bird_piece *q, struct bird_point at, double reach);
int bird_piece_pitch(double size);
struct bird_area bird_look_area(const struct bird_look *l);
struct bird_area bird_rest_area(struct bird_point at, double size);
void bird_piece_cut(struct bird_piece *q, const struct bird_plane *v, struct bird_point at, double size);
int bird_piece_detail(const struct bird_piece *q);
void bird_crop_take(struct bird_crop *c, unsigned char *to, const struct bird_plane *v, struct bird_point at, int pitch);
int bird_crop_cut(struct bird_piece *q, const struct bird_crop *c, const unsigned char *in, struct bird_point at);
float bird_crop_find(struct bird_patch *p, const struct bird_piece *t, const struct bird_crop *c, const unsigned char *in, struct bird_point at, double reach, struct bird_point *to, double *holds);
float bird_piece_find(struct bird_patch *p, const struct bird_piece *t, const struct bird_plane *v, struct bird_point at, double reach, struct bird_point *to);
int bird_rests(unsigned char *t, unsigned char *room, const struct bird_plane *v, struct bird_point at, double size, int again);

void bird_scene_cut(struct bird_scene *p, const struct bird_plane *v);
int bird_scene_find(const struct bird_scene *was, const struct bird_scene *is, struct bird_box bird, struct bird_box frame, struct bird_point *by);

void bird_focus_start(struct bird_focus *f);
struct bird_cells *bird_next(struct bird_focus *f);
struct bird_span bird_near(const struct bird_cells *at, const struct bird_box *body, const struct bird_box *aim);
struct bird_read bird_read(struct bird_focus *f, double ms, int of, int by, const struct bird_box *b, const struct bird_box *aim, int v);
struct bird_read bird_read_point(struct bird_focus *f, double ms, struct bird_point at, int v, int rough);
struct bird_read bird_read_area(struct bird_focus *f, double ms, struct bird_point at, struct bird_point cells);
void bird_follow_start(struct bird_focus *f);
void bird_follow_again(struct bird_focus *f);
int bird_follow(struct bird_focus *f, double ms, double sent, const struct bird_read *read, struct bird_reach reach, double *out);
void bird_follow_from(struct bird_focus *f, double ms, double at, double errs);
void bird_follow_zooms(struct bird_focus *f, double by, double errs);
void bird_follow_as(struct bird_focus *f, const struct bird_manner *as);
struct bird_read bird_read_none(const struct bird_focus *f);
struct bird_read bird_read_stock(struct bird_focus *f, int v, int rough);
double bird_errs(const struct bird_focus *f, const struct bird_read *r);
void bird_lens(struct bird_focus *f, double number, double large, double extends, double step);
double bird_bends(const struct bird_focus *f, double v, double h);
int bird_in_focus(const struct bird_focus *f, double ms, double ago, double lens, int was);
int bird_reached(const struct bird_focus *f, double lens);
int bird_finds_in(const struct bird_focus *f, struct bird_reach where);
void bird_sharp_start(struct bird_sharp *q);
void bird_sharp_goes(struct bird_sharp *q, double way);
double bird_walks(const struct bird_focus *f, double h);
int bird_sharp_here(const struct bird_sharp *q, double at, double same);
struct bird_reach bird_sharp_bare(const struct bird_sharp *q, double whole);
void bird_sharp_sees(struct bird_sharp *q, unsigned int ms, double at, double disk, double same, int stays);
int bird_on_its_way(const struct bird_focus *f, double lens, double moved);
int bird_within_sight(const struct bird_focus *f, double lens);
struct bird_reach bird_keeps(const struct bird_focus *f, double ms);

int bird_searches(const struct bird_search *q);
int bird_search_over(const struct bird_search *q);
void bird_search_ends(struct bird_search *q);
void bird_search_hears(struct bird_search *q, const struct bird_focus *f, double ms, int what);
int bird_search_due(const struct bird_search *q, const struct bird_focus *f, int unread);
void bird_search_begins(struct bird_search *q, const struct bird_focus *f, double lens, struct bird_ends ends, double first, int slow, int once);
int bird_search_finds(struct bird_search *q, const struct bird_focus *f, double lens, const struct bird_read *r);
void bird_search_goes(struct bird_search *q, const struct bird_focus *f, double h, double lens, struct bird_ends ends, double *out);

#endif
