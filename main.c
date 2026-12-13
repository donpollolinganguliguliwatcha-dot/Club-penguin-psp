/* Club Penguin (protótipo) para PSP – homebrew em C com PSPSDK/GU.
   Controles: analógico/direcional anda | L/R troca de cor no seletor | X confirma | SELECT volta ao seletor */
#include <pspkernel.h>
#include <pspdebug.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <pspgu.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "assets.h"

PSP_MODULE_INFO("ClubPenguinPSP", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);
PSP_HEAP_SIZE_KB(16384);

#define SCR_W 480
#define SCR_H 272
#define BUF_W 512
#define PI_F 3.14159265f

static unsigned int __attribute__((aligned(16))) list[262144];
static FILE *pack = NULL;

/* ---------- callbacks de saída ---------- */
static int exit_cb(int a, int b, void *c) { sceKernelExitGame(); return 0; }
static int cb_thread(SceSize s, void *p) {
    int id = sceKernelCreateCallback("exit", exit_cb, NULL);
    sceKernelRegisterExitCallback(id);
    sceKernelSleepThreadCB();
    return 0;
}
static void setup_callbacks(void) {
    int t = sceKernelCreateThread("cb", cb_thread, 0x11, 0xFA0, 0, NULL);
    if (t >= 0) sceKernelStartThread(t, 0, NULL);
}

/* ---------- pacote de dados ---------- */
static int open_pack(const char *argv0) {
    char path[512];
    if (argv0) {
        strncpy(path, argv0, 400); path[400] = 0;
        char *s = strrchr(path, '/'); if (!s) s = strrchr(path, '\\');
        if (s) { strcpy(s + 1, "gamedata.bin"); pack = fopen(path, "rb"); if (pack) return 1; }
    }
    const char *cands[] = { "disc0:/PSP_GAME/USRDIR/gamedata.bin", "umd0:/PSP_GAME/USRDIR/gamedata.bin",
                            "gamedata.bin", "ms0:/PSP/GAME/ClubPenguin/gamedata.bin", NULL };
    for (int i = 0; cands[i]; i++) { pack = fopen(cands[i], "rb"); if (pack) return 1; }
    return 0;
}

/* ---------- texturas ---------- */
typedef struct { unsigned char *data; int pw, ph, w, h, psm; } Tex;

static int pot(int n) { int p = 16; while (p < n) p <<= 1; return p; }

static void recolor(unsigned char *buf, int pw, int w, int h, unsigned int rgb) {
    const float baseL = 74.39f;
    int tr = (rgb >> 16) & 255, tg = (rgb >> 8) & 255, tb = rgb & 255;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        unsigned char *p = buf + (y * pw + x) * 4;
        if (p[3] == 0) continue;
        float r = p[0], g = p[1], b = p[2];
        if (b > r * 1.4f + 10.0f && b > g + 25.0f) {
            float k = (0.3f * r + 0.59f * g + 0.11f * b) / baseL;
            float nr = tr * k, ng = tg * k, nb = tb * k;
            p[0] = nr > 255 ? 255 : (unsigned char)nr;
            p[1] = ng > 255 ? 255 : (unsigned char)ng;
            p[2] = nb > 255 ? 255 : (unsigned char)nb;
        }
    }
}

/* tint: -1 = sem recolorir; senão cor RGB 0xRRGGBB */
static int load_img(int idx, Tex *t, long tint) {
    const ImgRef *r = &IMGS[idx];
    int w = r->w, h = r->h, bpp = r->fmt == 0 ? 4 : 2;
    t->w = w; t->h = h; t->pw = pot(w); t->ph = pot(h);
    t->psm = r->fmt == 0 ? GU_PSM_8888 : GU_PSM_5650;
    t->data = (unsigned char *)memalign(16, t->pw * t->ph * bpp);
    if (!t->data) return 0;
    memset(t->data, 0, t->pw * t->ph * bpp);
    fseek(pack, r->off + 8, SEEK_SET);
    for (int y = 0; y < h; y++) fread(t->data + y * t->pw * bpp, 1, w * bpp, pack);
    if (tint >= 0 && bpp == 4) recolor(t->data, t->pw, w, h, (unsigned int)tint);
    sceKernelDcacheWritebackAll();
    return 1;
}
static void free_tex(Tex *t) { if (t->data) { free(t->data); t->data = NULL; } }

/* ---------- desenho ---------- */
typedef struct { float u, v, x, y, z; } TVtx;
typedef struct { unsigned int c; float x, y, z; } CVtx;

static void init_gu(void) {
    sceGuInit();
    sceGuStart(GU_DIRECT, list);
    sceGuDrawBuffer(GU_PSM_8888, (void *)0, BUF_W);
    sceGuDispBuffer(SCR_W, SCR_H, (void *)0x88000, BUF_W);
    sceGuDepthBuffer((void *)0x110000, BUF_W);
    sceGuOffset(2048 - (SCR_W / 2), 2048 - (SCR_H / 2));
    sceGuViewport(2048, 2048, SCR_W, SCR_H);
    sceGuDepthRange(65535, 0);
    sceGuScissor(0, 0, SCR_W, SCR_H);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDisable(GU_CULL_FACE);
    sceGuShadeModel(GU_SMOOTH);
    sceGuEnable(GU_TEXTURE_2D);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    sceGuTexFunc(GU_TFX_REPLACE, GU_TCC_RGBA);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);
}

static void bind(const Tex *t, int filter) {
    sceGuTexMode(t->psm, 0, 0, 0);
    sceGuTexImage(0, t->pw, t->ph, t->pw, t->data);
    sceGuTexFilter(filter, filter);
}

static void quad(const Tex *t, float x, float y, float w, float h, float u0, float v0, float u1, float v1) {
    TVtx *v = (TVtx *)sceGuGetMemory(2 * sizeof(TVtx));
    /* modo 2D (through): UV em texels, nao normalizado */
    v[0].u = u0 * t->pw; v[0].v = v0 * t->ph; v[0].x = x;     v[0].y = y;     v[0].z = 0;
    v[1].u = u1 * t->pw; v[1].v = v1 * t->ph; v[1].x = x + w; v[1].y = y + h; v[1].z = 0;
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_32BITF | GU_VERTEX_32BITF | GU_TRANSFORM_2D, 2, 0, v);
}

static void fillrect(float x, float y, float w, float h, unsigned int abgr) {
    sceGuDisable(GU_TEXTURE_2D);
    CVtx *v = (CVtx *)sceGuGetMemory(2 * sizeof(CVtx));
    v[0].c = abgr; v[0].x = x;     v[0].y = y;     v[0].z = 0;
    v[1].c = abgr; v[1].x = x + w; v[1].y = y + h; v[1].z = 0;
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D, 2, 0, v);
    sceGuEnable(GU_TEXTURE_2D);
}

static unsigned int rgb_to_abgr(unsigned int rgb) {
    return 0xFF000000u | ((rgb & 0xFF) << 16) | (rgb & 0xFF00) | ((rgb >> 16) & 0xFF);
}

/* ---------- jogo ---------- */
static Tex atlas, ring;
/* linhas do atlas por direção: E SE S SW W NW N NE (flip = espelhado) */
static const int DIR_ROW[8]  = { 2, 1, 0, 1, 2, 3, 4, 3 };
static const int DIR_FLIP[8] = { 1, 1, 0, 0, 0, 0, 0, 1 };

typedef struct {
    int idx;
    Tex *tiles; int ntiles;
    Tex *props; int nprops;
    unsigned char *grid;
} Room;
static Room room;

static void unload_room(void) {
    if (room.tiles) { for (int i = 0; i < room.ntiles; i++) free_tex(&room.tiles[i]); free(room.tiles); room.tiles = NULL; }
    if (room.props) { for (int i = 0; i < room.nprops; i++) free_tex(&room.props[i]); free(room.props); room.props = NULL; }
    if (room.grid) { free(room.grid); room.grid = NULL; }
}

static void load_room(int idx) {
    unload_room();
    const RoomDef *rd = &ROOMS[idx];
    room.idx = idx;
    room.ntiles = rd->tx * rd->ty;
    room.tiles = (Tex *)calloc(room.ntiles, sizeof(Tex));
    for (int i = 0; i < room.ntiles; i++) load_img(rd->tile0 + i, &room.tiles[i], -1);
    room.nprops = rd->nprops;
    room.props = (Tex *)calloc(rd->nprops > 0 ? rd->nprops : 1, sizeof(Tex));
    for (int i = 0; i < rd->nprops; i++) load_img(PROPS[rd->prop0 + i].img, &room.props[i], -1);
    room.grid = (unsigned char *)malloc(rd->cols * rd->rows);
    fseek(pack, rd->grid_off, SEEK_SET);
    fread(room.grid, 1, rd->cols * rd->rows, pack);
}

static int walkable(float x, float y) {
    const RoomDef *rd = &ROOMS[room.idx];
    if (x < 0 || y < 0) return 0;
    int cx = (int)(x / GRID_CELL), cy = (int)(y / GRID_CELL);
    if (cx >= rd->cols || cy >= rd->rows) return 0;
    return room.grid[cy * rd->cols + cx] == 1;
}

static void snap_walkable(float *px, float *py) {
    if (walkable(*px, *py)) return;
    const RoomDef *rd = &ROOMS[room.idx];
    int cx = (int)(*px / GRID_CELL), cy = (int)(*py / GRID_CELL);
    int maxr = rd->cols > rd->rows ? rd->cols : rd->rows;
    for (int r = 1; r < maxr; r++) {
        for (int j = cy - r; j <= cy + r; j++) for (int i = cx - r; i <= cx + r; i++) {
            if ((abs(i - cx) > abs(j - cy) ? abs(i - cx) : abs(j - cy)) != r) continue;
            if (i < 0 || j < 0 || i >= rd->cols || j >= rd->rows) continue;
            if (room.grid[j * rd->cols + i]) { *px = (i + 0.5f) * GRID_CELL; *py = (j + 0.5f) * GRID_CELL; return; }
        }
    }
}

typedef struct { float x, y, t; int dir, moving; } Player;
static Player pl;
static int prev_room = 0;

static void enter_room(int idx, float x, float y, int dir) {
    prev_room = room.idx;
    load_room(idx);
    pl.x = x; pl.y = y; pl.dir = dir & 7; pl.t = 0; pl.moving = 0;
    snap_walkable(&pl.x, &pl.y);
}

static void check_doors(void) {
    const RoomDef *rd = &ROOMS[room.idx];
    for (int i = 0; i < rd->ndoors; i++) {
        const DoorDef *d = &DOORS[rd->door0 + i];
        if (pl.x >= d->r[0] && pl.x <= d->r[2] && pl.y >= d->r[1] && pl.y <= d->r[3]) {
            if (d->to == -2) {
                const int *b = d->bk + 6;
                if (prev_room == ROOM_VILLAGE) b = d->bk;
                else if (prev_room == ROOM_RINK) b = d->bk + 3;
                enter_room(prev_room, (float)b[0], (float)b[1], b[2]);
            } else {
                enter_room(d->to, (float)d->sx, (float)d->sy, d->dir);
            }
            return;
        }
    }
}

static void draw_penguin(float sx, float sy, float size, int row, int frame, int flip) {
    float u0 = (frame * 36.0f) / atlas.pw, u1 = ((frame + 1) * 36.0f) / atlas.pw;
    float v0 = (row * 36.0f) / atlas.ph, v1 = ((row + 1) * 36.0f) / atlas.ph;
    if (flip) { float t = u0; u0 = u1; u1 = t; }
    bind(&atlas, GU_LINEAR);
    quad(&atlas, floorf(sx + 0.5f), floorf(sy + 0.5f), size, size, u0, v0, u1, v1);
}

static void draw_game(void) {
    const RoomDef *rd = &ROOMS[room.idx];
    float S = rd->s, k = rd->u * S;
    int rw = (int)(rd->w * S + 0.5f), rh = (int)(rd->h * S + 0.5f);
    int camx = rw > SCR_W ? (int)(pl.x * S - SCR_W / 2) : (rw - SCR_W) / 2;
    int camy = rh > SCR_H ? (int)(pl.y * S - SCR_H / 2) : (rh - SCR_H) / 2;
    if (rw > SCR_W) { if (camx < 0) camx = 0; if (camx > rw - SCR_W) camx = rw - SCR_W; }
    if (rh > SCR_H) { if (camy < 0) camy = 0; if (camy > rh - SCR_H) camy = rh - SCR_H; }

    /* cenário em blocos de 256 */
    for (int j = 0; j < rd->ty; j++) for (int i = 0; i < rd->tx; i++) {
        Tex *t = &room.tiles[j * rd->tx + i];
        if (!t->data) continue;
        bind(t, GU_NEAREST);
        quad(t, (float)(i * 256 - camx), (float)(j * 256 - camy), (float)t->w, (float)t->h,
             0.0f, 0.0f, (float)t->w / t->pw, (float)t->h / t->ph);
    }
    float px = pl.x * S - camx, py = pl.y * S - camy;

    /* anel de seleção */
    float rwid = 57.0f * k, rhei = 33.5f * k;
    bind(&ring, GU_LINEAR);
    quad(&ring, px - rwid / 2, py - rhei / 2, rwid, rhei, 0, 0, (float)ring.w / ring.pw, (float)ring.h / ring.ph);

    /* pinguim (célula de 144 px * 0,5 * u * S) */
    float size = 72.0f * k;
    int row = DIR_ROW[pl.dir], frame = pl.moving ? ((int)(pl.t * 25.0f) % 8) : 0;
    draw_penguin(px - 35.0f * k, py - 63.9f * k, size, row, frame, DIR_FLIP[pl.dir]);

    /* móveis na frente do pinguim quando ele está atrás deles */
    for (int i = 0; i < rd->nprops; i++) {
        const PropDef *p = &PROPS[rd->prop0 + i];
        float den = p->b[2] - p->b[0]; if (den == 0) den = 1;
        float t = (pl.x - p->b[0]) / den; if (t < 0) t = 0; if (t > 1) t = 1;
        if (pl.y < p->b[1] + (p->b[3] - p->b[1]) * t) {
            Tex *pt = &room.props[i];
            if (!pt->data) continue;
            bind(pt, GU_LINEAR);
            quad(pt, floorf(p->x * S + 0.5f) - camx, floorf(p->y * S + 0.5f) - camy, (float)pt->w, (float)pt->h,
                 0, 0, (float)pt->w / pt->pw, (float)pt->h / pt->ph);
        }
    }
}

static void update_game(const SceCtrlData *pad, float dt) {
    const RoomDef *rd = &ROOMS[room.idx];
    float ax = 0, ay = 0;
    if (pad->Buttons & PSP_CTRL_LEFT)  ax -= 1;
    if (pad->Buttons & PSP_CTRL_RIGHT) ax += 1;
    if (pad->Buttons & PSP_CTRL_UP)    ay -= 1;
    if (pad->Buttons & PSP_CTRL_DOWN)  ay += 1;
    int lx = pad->Lx - 128, ly = pad->Ly - 128;
    if (abs(lx) > 35 || abs(ly) > 35) { ax = lx / 128.0f; ay = ly / 128.0f; }
    float len = sqrtf(ax * ax + ay * ay);
    if (len > 1.0f) { ax /= len; ay /= len; len = 1.0f; }
    if (len > 0.1f) {
        float a = atan2f(ay, ax);
        pl.dir = ((int)floorf(a / (PI_F / 4.0f) + 0.5f) + 8) % 8;
        float step = 230.0f * rd->u * dt;
        float nx = pl.x + ax * step, ny = pl.y + ay * step;
        if (walkable(nx, ny)) { pl.x = nx; pl.y = ny; }
        else if (walkable(nx, pl.y)) pl.x = nx;
        else if (walkable(pl.x, ny)) pl.y = ny;
        pl.moving = 1; pl.t += dt;
    } else { pl.moving = 0; pl.t = 0; }
    check_doors();
}

/* ---------- seletor de cor ---------- */
static void draw_picker(int sel, float t) {
    fillrect(0, 0, SCR_W, SCR_H, 0xFFA85E0E);
    const float sw = 40, gap = 12, x0 = 24, y0 = 40;
    for (int i = 0; i < NCOLORS; i++) {
        float x = x0 + (i % 5) * (sw + gap), y = y0 + (i / 5) * (sw + gap);
        if (i == sel) fillrect(x - 5, y - 5, sw + 10, sw + 10, 0xFFFFFFFF);
        fillrect(x, y, sw, sw, rgb_to_abgr(COLOR_RGB[i]));
    }
    int frame = (int)(t * 25.0f) % 8;
    fillrect(300, 40, 144, 160, 0x60FFFFFF);
    draw_penguin(300 + 6, 40 + 8, 132, 0, frame, 0);
}

int main(int argc, char **argv) {
    setup_callbacks();
    if (!open_pack(argc > 0 ? argv[0] : NULL)) {
        pspDebugScreenInit();
        pspDebugScreenPrintf("Nao achei gamedata.bin.\nColoque-o na mesma pasta do EBOOT.PBP\n(ou em PSP_GAME/USRDIR na ISO).\n");
        sceKernelDelayThread(10 * 1000000);
        sceKernelExitGame();
        return 0;
    }
    init_gu();
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
    load_img(RING_IMG, &ring, -1);

    int color = 0, state = 0;          /* 0 = seletor, 1 = jogo */
    load_img(ATLAS_IMG, &atlas, (long)COLOR_RGB[color]);
    room.idx = ROOM_TOWN; room.tiles = NULL; room.props = NULL; room.grid = NULL;

    SceCtrlData pad; unsigned int prev = 0;
    float picker_t = 0;
    unsigned long long last = sceKernelGetSystemTimeWide();

    while (1) {
        sceCtrlPeekBufferPositive(&pad, 1);
        unsigned long long now = sceKernelGetSystemTimeWide();
        float dt = (now - last) / 1000000.0f; last = now;
        if (dt > 0.05f) dt = 0.05f;
        unsigned int pressed = pad.Buttons & ~prev; prev = pad.Buttons;

        if (state == 0) {
            int ns = color;
            if (pressed & (PSP_CTRL_RIGHT | PSP_CTRL_RTRIGGER)) ns = (color + 1) % NCOLORS;
            if (pressed & (PSP_CTRL_LEFT | PSP_CTRL_LTRIGGER)) ns = (color + NCOLORS - 1) % NCOLORS;
            if (pressed & PSP_CTRL_DOWN) ns = (color + 5) % NCOLORS;
            if (pressed & PSP_CTRL_UP) ns = (color + NCOLORS - 5) % NCOLORS;
            if (ns != color) { color = ns; free_tex(&atlas); load_img(ATLAS_IMG, &atlas, (long)COLOR_RGB[color]); }
            picker_t += dt;
            if (pressed & (PSP_CTRL_CROSS | PSP_CTRL_START)) {
                state = 1;
                load_room(ROOM_TOWN);
                pl.x = START_X; pl.y = START_Y; pl.dir = 2; pl.t = 0; pl.moving = 0;
                snap_walkable(&pl.x, &pl.y);
            }
        } else {
            update_game(&pad, dt);
            if (pressed & PSP_CTRL_SELECT) state = 0;
        }

        sceGuStart(GU_DIRECT, list);
        sceGuClearColor(0xFF000000);
        sceGuClear(GU_COLOR_BUFFER_BIT);
        if (state == 0) draw_picker(color, picker_t); else draw_game();
        sceGuFinish();
        sceGuSync(0, 0);
        sceDisplayWaitVblankStart();
        sceGuSwapBuffers();
    }
    return 0;
}
