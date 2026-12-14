/* Club Penguin (protótipo) para PSP – v2: login, criador de cor, 13 salas, toolbar, chat com
   teclado virtual, emojis, dança, bola de neve, música. Homebrew em C (PSPSDK + GU). */
#include <pspkernel.h>
#include <pspdebug.h>
#include <pspdisplay.h>
#include <pspctrl.h>
#include <pspgu.h>
#include <pspaudio.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "assets.h"

PSP_MODULE_INFO("ClubPenguinPSP", 0, 2, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);
PSP_HEAP_SIZE_KB(16384);

#define SCR_W 480
#define SCR_H 272
#define BUF_W 512
#define PI_F 3.14159265f
#define WHITE 0xFFFFFFFFu
#define RGBA(r,g,b,a) ((unsigned)(((a)<<24)|((b)<<16)|((g)<<8)|(r)))
#define RGB(r,g,b) RGBA(r,g,b,255)
#define VT (GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D)
#define VC (GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D)
#define BTN_NAV (PSP_CTRL_LEFT | PSP_CTRL_RIGHT | PSP_CTRL_UP | PSP_CTRL_DOWN)

static unsigned int __attribute__((aligned(16))) list[262144];
static FILE *pack = NULL;
static char pack_path[512];

static float clampf(float v, float a, float b) { return v < a ? a : (v > b ? b : v); }
static int clampi(int v, int a, int b) { return v < a ? a : (v > b ? b : v); }
static unsigned int mulcol(unsigned int c, int a) { /* alfa 0..255 */
    return (c & 0x00FFFFFFu) | ((unsigned)(((c >> 24) * a) / 255) << 24);
}
static unsigned int rgb_to_abgr(unsigned int rgb, int a) {
    return RGBA((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, a);
}

/* ================================================================== saída */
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

/* ================================================================== pacote */
static int open_pack(const char *argv0) {
    char path[512];
    if (argv0) {
        strncpy(path, argv0, 400); path[400] = 0;
        char *s = strrchr(path, '/'); if (!s) s = strrchr(path, '\\');
        if (s) { strcpy(s + 1, "gamedata.bin"); pack = fopen(path, "rb"); if (pack) { strcpy(pack_path, path); return 1; } }
    }
    const char *cands[] = { "disc0:/PSP_GAME/USRDIR/gamedata.bin", "umd0:/PSP_GAME/USRDIR/gamedata.bin",
                            "gamedata.bin", "ms0:/PSP/GAME/ClubPenguin/gamedata.bin", NULL };
    for (int i = 0; cands[i]; i++) { pack = fopen(cands[i], "rb"); if (pack) { strcpy(pack_path, cands[i]); return 1; } }
    return 0;
}

/* ================================================================== texturas */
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

/* tint: -1 = nada; senão 0xRRGGBB (recolore o azul do atlas de caminhada) */
static int load_img(int idx, Tex *t, long tint) {
    const ImgRef *r = &IMGS[idx];
    int w = r->w, h = r->h, bpp = r->fmt == 0 ? 4 : 2;
    memset(t, 0, sizeof(*t));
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

/* ================================================================== desenho básico */
typedef struct { float u, v; unsigned int c; float x, y, z; } TVtx;
typedef struct { unsigned int c; float x, y, z; } CVtx;
static int tex_on = 1;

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
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);
}

static void tex_enable(int on) {
    if (on == tex_on) return;
    if (on) sceGuEnable(GU_TEXTURE_2D); else sceGuDisable(GU_TEXTURE_2D);
    tex_on = on;
}
static void bind(const Tex *t, int filter) {
    tex_enable(1);
    sceGuTexMode(t->psm, 0, 0, 0);
    sceGuTexImage(0, t->pw, t->ph, t->pw, t->data);
    sceGuTexFilter(filter, filter);
}
/* UV em TEXELS (modo 2D do GU) */
static void qt(float x, float y, float w, float h, float u0, float v0, float u1, float v1, unsigned int col) {
    TVtx *v = (TVtx *)sceGuGetMemory(2 * sizeof(TVtx));
    v[0].u = u0; v[0].v = v0; v[0].c = col; v[0].x = x;     v[0].y = y;     v[0].z = 0;
    v[1].u = u1; v[1].v = v1; v[1].c = col; v[1].x = x + w; v[1].y = y + h; v[1].z = 0;
    sceGuDrawArray(GU_SPRITES, VT, 2, 0, v);
}
static void draw_tex(const Tex *t, float x, float y, float w, float h, unsigned int col, int filter) {
    bind(t, filter);
    qt(x, y, w, h, 0, 0, (float)t->w, (float)t->h, col);
}
static void fill(float x, float y, float w, float h, unsigned int col) {
    tex_enable(0);
    CVtx *v = (CVtx *)sceGuGetMemory(2 * sizeof(CVtx));
    v[0].c = col; v[0].x = x;     v[0].y = y;     v[0].z = 0;
    v[1].c = col; v[1].x = x + w; v[1].y = y + h; v[1].z = 0;
    sceGuDrawArray(GU_SPRITES, VC, 2, 0, v);
}
static void fan(const float *pts, int n, unsigned int col) { /* polígono convexo, pts = x,y,x,y.. */
    tex_enable(0);
    CVtx *v = (CVtx *)sceGuGetMemory(n * sizeof(CVtx));
    for (int i = 0; i < n; i++) { v[i].c = col; v[i].x = pts[i * 2]; v[i].y = pts[i * 2 + 1]; v[i].z = 0; }
    sceGuDrawArray(GU_TRIANGLE_FAN, VC, n, 0, v);
}
static void tri(float x0, float y0, float x1, float y1, float x2, float y2, unsigned int col) {
    float p[6] = { x0, y0, x1, y1, x2, y2 }; fan(p, 3, col);
}
static void seg(float x0, float y0, float x1, float y1, float th, unsigned int col) {
    float dx = x1 - x0, dy = y1 - y0, l = sqrtf(dx * dx + dy * dy);
    if (l < 0.001f) return;
    float nx = -dy / l * th * 0.5f, ny = dx / l * th * 0.5f;
    tex_enable(0);
    CVtx *v = (CVtx *)sceGuGetMemory(4 * sizeof(CVtx));
    v[0].c = col; v[0].x = x0 + nx; v[0].y = y0 + ny; v[0].z = 0;
    v[1].c = col; v[1].x = x0 - nx; v[1].y = y0 - ny; v[1].z = 0;
    v[2].c = col; v[2].x = x1 + nx; v[2].y = y1 + ny; v[2].z = 0;
    v[3].c = col; v[3].x = x1 - nx; v[3].y = y1 - ny; v[3].z = 0;
    sceGuDrawArray(GU_TRIANGLE_STRIP, VC, 4, 0, v);
}
static void frame_rect(float x, float y, float w, float h, float th, unsigned int col) {
    fill(x, y, w, th, col); fill(x, y + h - th, w, th, col);
    fill(x, y + th, th, h - 2 * th, col); fill(x + w - th, y + th, th, h - 2 * th, col);
}
/* retângulo arredondado (preenchido) */
static int rrect_pts(float *p, float x, float y, float w, float h, float r) {
    int n = 0;
    const float cx[4] = { x + w - r, x + w - r, x + r, x + r }, cy[4] = { y + r, y + h - r, y + h - r, y + r };
    for (int c = 0; c < 4; c++) {
        for (int i = 0; i <= 5; i++) {
            float a = (-90.0f + c * 90.0f + i * 18.0f) * PI_F / 180.0f;
            p[n * 2] = cx[c] + cosf(a) * r; p[n * 2 + 1] = cy[c] + sinf(a) * r; n++;
        }
    }
    return n;
}
static void fill_rrect(float x, float y, float w, float h, float r, unsigned int col) {
    float p[48 * 2]; int n = rrect_pts(p, x, y, w, h, r); fan(p, n, col);
}

/* ================================================================== texto */
typedef struct { unsigned short x, y, w, h; short xo, yo, adv; } Glyph;
typedef struct { Tex atlas; Glyph g[256]; int asc, lh, size; } Font;
static Font fonts[NFONTS];

static void load_fonts(void) {
    for (int i = 0; i < NFONTS; i++) {
        load_img(FONTS[i].img, &fonts[i].atlas, -1);
        fseek(pack, FONTS[i].goff, SEEK_SET);
        fread(fonts[i].g, sizeof(Glyph), 256, pack);
        fonts[i].asc = FONTS[i].asc; fonts[i].lh = FONTS[i].lh; fonts[i].size = FONTS[i].size;
    }
}
static Font *font_sz(int size) {
    Font *best = &fonts[0]; int bd = 1000;
    for (int i = 0; i < NFONTS; i++) { int d = abs(fonts[i].size - size); if (d < bd) { bd = d; best = &fonts[i]; } }
    return best;
}
static const Glyph *glyph(const Font *f, unsigned char c) {
    const Glyph *g = &f->g[c];
    if (g->adv == 0 && g->w == 0) g = &f->g[(int)'?'];
    return g;
}
static int text_w(const Font *f, const char *s) {
    int w16 = 0;
    for (; *s; s++) w16 += glyph(f, (unsigned char)*s)->adv;
    return (w16 + 8) / 16;
}
static int text_wn(const Font *f, const char *s, int n) {
    int w16 = 0;
    for (int i = 0; i < n && s[i]; i++) w16 += glyph(f, (unsigned char)s[i])->adv;
    return (w16 + 8) / 16;
}
/* y = linha de base */
static void text_draw(const Font *f, int x, int y, const char *s, unsigned int col) {
    bind(&f->atlas, GU_NEAREST);
    int pen = 0;
    for (; *s; s++) {
        const Glyph *g = glyph(f, (unsigned char)*s);
        if (g->w) qt((float)(x + (pen + 8) / 16 + g->xo), (float)(y + g->yo), (float)g->w, (float)g->h,
                     (float)g->x, (float)g->y, (float)(g->x + g->w), (float)(g->y + g->h), col);
        pen += g->adv;
    }
}
static void text_center(const Font *f, int cx, int y, const char *s, unsigned int col) {
    text_draw(f, cx - text_w(f, s) / 2, y, s, col);
}
static void text_right(const Font *f, int rx, int y, const char *s, unsigned int col) {
    text_draw(f, rx - text_w(f, s), y, s, col);
}
static void text_shadow(const Font *f, int x, int y, const char *s, unsigned int col, unsigned int sh) {
    text_draw(f, x + 1, y + 1, s, sh); text_draw(f, x, y, s, col);
}

/* ================================================================== entrada */
typedef struct { unsigned int held, pressed, nav; int lx, ly; float hold[4]; } Input;
static Input in;
static const unsigned int NAVB[4] = { PSP_CTRL_LEFT, PSP_CTRL_RIGHT, PSP_CTRL_UP, PSP_CTRL_DOWN };

static void read_input(float dt, int analog_nav) {
    SceCtrlData pad;
    static unsigned int prev = 0;
    sceCtrlPeekBufferPositive(&pad, 1);
    in.lx = pad.Lx - 128; in.ly = pad.Ly - 128;
    unsigned int h = pad.Buttons;
    if (analog_nav) {
        if (in.lx < -70) h |= PSP_CTRL_LEFT;
        if (in.lx > 70) h |= PSP_CTRL_RIGHT;
        if (in.ly < -70) h |= PSP_CTRL_UP;
        if (in.ly > 70) h |= PSP_CTRL_DOWN;
    }
    in.held = h;
    in.pressed = h & ~prev;
    in.nav = 0;
    for (int i = 0; i < 4; i++) {
        if (h & NAVB[i]) {
            if (in.pressed & NAVB[i]) { in.hold[i] = 0; in.nav |= NAVB[i]; }
            else { in.hold[i] += dt; if (in.hold[i] > 0.35f) { in.hold[i] -= 0.09f; in.nav |= NAVB[i]; } }
        } else in.hold[i] = 0;
    }
    prev = h;
}

/* ================================================================== música (IMA ADPCM 22,05 kHz) */
static volatile int mus_want = -1;
static const int ima_idx[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };
static const short ima_step[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107,
    118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
    1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894,
    6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
    32767 };

/* decodifica um bloco MS-IMA mono; devolve nº de amostras */
static int ima_block(const unsigned char *b, int blk, short *out) {
    int pred = (short)(b[0] | (b[1] << 8)), idx = b[2], n = 0;
    if (idx > 88) idx = 88;
    out[n++] = (short)pred;
    for (int i = 4; i < blk; i++) {
        for (int k = 0; k < 2; k++) {
            int nib = (k == 0) ? (b[i] & 15) : (b[i] >> 4);
            int step = ima_step[idx], diff = ((2 * (nib & 7) + 1) * step) >> 3;
            pred += (nib & 8) ? -diff : diff;
            pred = clampi(pred, -32768, 32767);
            idx = clampi(idx + ima_idx[nib & 7], 0, 88);
            out[n++] = (short)pred;
        }
    }
    return n;
}

static int audio_thread(SceSize args, void *argp) {
    int ch = sceAudioChReserve(PSP_AUDIO_NEXT_CHANNEL, 1024, PSP_AUDIO_FORMAT_STEREO);
    if (ch < 0) return 0;
    FILE *f = fopen(pack_path, "rb");
    static short out[2048] __attribute__((aligned(64)));
    static short samp[4096];
    unsigned char *buf = NULL;
    int cur = -1, blk = 512, nblocks = 0, bi = 0, sn = 0, si = 0, prev = 0;
    while (1) {
        int want = mus_want;
        if (want != cur) {
            if (buf) { free(buf); buf = NULL; }
            cur = want; bi = 0; sn = 0; si = 0; prev = 0;
            if (cur >= 0 && f) {
                buf = (unsigned char *)malloc(TRACKS[cur].size);
                if (buf) {
                    fseek(f, TRACKS[cur].off, SEEK_SET);
                    fread(buf, 1, TRACKS[cur].size, f);
                    blk = TRACKS[cur].block; nblocks = TRACKS[cur].size / blk;
                }
            }
        }
        if (!buf || nblocks <= 0) {
            memset(out, 0, sizeof(out));
            sceAudioOutputBlocking(ch, PSP_AUDIO_VOLUME_MAX, out);
            continue;
        }
        for (int i = 0; i < 512; i++) {
            if (si >= sn) {
                sn = ima_block(buf + bi * blk, blk, samp); si = 0;
                bi++; if (bi >= nblocks) bi = 0;
            }
            int s = samp[si++];
            int a = (prev + s) / 2;
            prev = s;
            out[i * 4 + 0] = (short)(a * 3 / 4); out[i * 4 + 1] = (short)(a * 3 / 4);
            out[i * 4 + 2] = (short)(s * 3 / 4); out[i * 4 + 3] = (short)(s * 3 / 4);
        }
        sceAudioOutputBlocking(ch, PSP_AUDIO_VOLUME_MAX * 3 / 4, out);
    }
    return 0;
}
static void start_audio(void) {
    int t = sceKernelCreateThread("audio", audio_thread, 0x12, 0x10000, 0, NULL);
    if (t >= 0) sceKernelStartThread(t, 0, NULL);
}

/* ================================================================== contas (arquivo no cartão de memória) */
typedef struct { char name[20]; unsigned int salt, h1, h2; int color, used; } Acc;
typedef struct { unsigned int magic; char session[20]; char last[20]; Acc acc[8]; } Save;
static Save save;
static const char *SAVE_DIR = "ms0:/PSP/GAME/ClubPenguin";
static const char *SAVE_FILE = "ms0:/PSP/GAME/ClubPenguin/accounts.dat";

static void save_load(void) {
    memset(&save, 0, sizeof(save));
    FILE *f = fopen(SAVE_FILE, "rb");
    if (f) { Save tmp; if (fread(&tmp, sizeof(tmp), 1, f) == 1 && tmp.magic == 0x43504B31u) save = tmp; fclose(f); }
    save.magic = 0x43504B31u;
}
static int save_write(void) {
    sceIoMkdir("ms0:/PSP", 0777); sceIoMkdir("ms0:/PSP/GAME", 0777); sceIoMkdir(SAVE_DIR, 0777);
    FILE *f = fopen(SAVE_FILE, "wb");
    if (!f) return 0;
    fwrite(&save, sizeof(save), 1, f); fclose(f);
    return 1;
}
static int ieq(const char *a, const char *b) {
    for (; *a && *b; a++, b++) {
        char x = *a, y = *b;
        if (x >= 'A' && x <= 'Z') x += 32;
        if (y >= 'A' && y <= 'Z') y += 32;
        if (x != y) return 0;
    }
    return *a == *b;
}
static Acc *acc_find(const char *name) {
    for (int i = 0; i < 8; i++) if (save.acc[i].used && ieq(save.acc[i].name, name)) return &save.acc[i];
    return NULL;
}
static void hash_pw(unsigned int salt, const char *pw, unsigned int *o1, unsigned int *o2) {
    unsigned int h1 = 0xdeadbeefu ^ salt, h2 = 0x41c6ce57u;
    for (int r = 0; r < 2000; r++) for (const char *p = pw; *p; p++) {
        unsigned int c = (unsigned char)*p;
        h1 = (h1 ^ c) * 2654435761u; h2 = (h2 ^ c) * 1597334677u;
        h1 ^= h2 >> 15; h2 ^= h1 >> 13;
    }
    *o1 = h1; *o2 = h2;
}
static Acc *cur_acc = NULL;
static void login_open(int force);
static void creator_open(int from_game);

/* ================================================================== teclado virtual */
#define K_SHIFT 0x100
#define K_PAGE  0x101
#define K_SPACE 0x102
#define K_BKSP  0x103
#define K_ENTER 0x104
typedef struct { int active; char *buf; int max; int masked; int page, shift, row, col; int result; } Kb;
static Kb kb;
static const unsigned char KP0[4][11] = { "1234567890", "qwertyuiop", "asdfghjkl!", "zxcvbnm,.?" };
static const unsigned char KP1[4][11] = { "!@#$%&*()_", "-+=/\\|:;\"'", "<>[]{}~^`.", { '?', ',', 0xBF, 0xA1, 0xAA, 0xBA, 0xAB, 0xBB, 0xB0, 0xB7, 0 } };
static const unsigned char KP2[4][11] = {
    { 0xE1, 0xE0, 0xE2, 0xE3, 0xE4, 0xE9, 0xE8, 0xEA, 0xEB, 0xED, 0 },
    { 0xEC, 0xEE, 0xEF, 0xF3, 0xF2, 0xF4, 0xF5, 0xF6, 0xFA, 0xF9, 0 },
    { 0xFB, 0xFC, 0xE7, 0xF1, 0xDF, 0xE6, 0xF8, 0xE5, 0xF0, 0xFE, 0 },
    { 0xC1, 0xC0, 0xC2, 0xC3, 0xC9, 0xCA, 0xCD, 0xD3, 0xD4, 0xD5, 0 } };

static int kb_key(int row, int col) {
    if (row == 4) { const int sp[5] = { K_SHIFT, K_PAGE, K_SPACE, K_BKSP, K_ENTER }; return sp[clampi(col, 0, 4)]; }
    col = clampi(col, 0, 9);
    int c = (kb.page == 0) ? KP0[row][col] : (kb.page == 1) ? KP1[row][col] : KP2[row][col];
    if (kb.shift) {
        if (kb.page == 0 && c >= 'a' && c <= 'z') c -= 32;
        else if (kb.page == 2 && row < 3 && c >= 0xE0 && c <= 0xFE && c != 0xF7 && c != 0xDF) c -= 32;
    }
    return c;
}
static void kb_open(char *buf, int max, int masked) {
    kb.active = 1; kb.buf = buf; kb.max = max; kb.masked = masked; kb.result = 0;
    if (kb.row > 4) kb.row = 1;
}
static void kb_type(int key) {
    int len = (int)strlen(kb.buf);
    if (key == K_SHIFT) kb.shift = !kb.shift;
    else if (key == K_PAGE) { kb.page = (kb.page + 1) % 3; }
    else if (key == K_SPACE) { if (len < kb.max) { kb.buf[len] = ' '; kb.buf[len + 1] = 0; } }
    else if (key == K_BKSP) { if (len > 0) kb.buf[len - 1] = 0; }
    else if (key == K_ENTER) { kb.active = 0; kb.result = 1; }
    else if (len < kb.max) { kb.buf[len] = (char)key; kb.buf[len + 1] = 0; }
}
/* devolve 0 = aberto, 1 = Enter, 2 = cancelado */
static int kb_update(void) {
    if (in.nav & PSP_CTRL_LEFT) kb.col--;
    if (in.nav & PSP_CTRL_RIGHT) kb.col++;
    int maxc = (kb.row == 4) ? 4 : 9;
    if (in.nav & PSP_CTRL_UP) { int o = kb.row; kb.row = (kb.row + 4) % 5; if (o == 4) kb.col = clampi(kb.col * 2 + 1, 0, 9); else if (kb.row == 4) kb.col = clampi(kb.col / 2, 0, 4); }
    if (in.nav & PSP_CTRL_DOWN) { int o = kb.row; kb.row = (kb.row + 1) % 5; if (o == 4) kb.col = clampi(kb.col * 2 + 1, 0, 9); else if (kb.row == 4) kb.col = clampi(kb.col / 2, 0, 4); }
    maxc = (kb.row == 4) ? 4 : 9;
    if (kb.col < 0) kb.col = maxc;
    if (kb.col > maxc) kb.col = 0;
    if (in.pressed & PSP_CTRL_CROSS) kb_type(kb_key(kb.row, kb.col));
    if (in.pressed & PSP_CTRL_SQUARE) kb_type(K_BKSP);
    if (in.pressed & PSP_CTRL_TRIANGLE) kb_type(K_SPACE);
    if (in.pressed & PSP_CTRL_LTRIGGER) kb.shift = !kb.shift;
    if (in.pressed & PSP_CTRL_RTRIGGER) kb.page = (kb.page + 1) % 3;
    if (in.pressed & PSP_CTRL_START) { kb.active = 0; kb.result = 1; }
    if (in.pressed & PSP_CTRL_CIRCLE) { kb.active = 0; kb.result = 2; }
    return kb.active ? 0 : kb.result;
}
static void kb_draw(int ytop) {
    const Font *f = font_sz(12), *fs = font_sz(9);
    fill(0, (float)ytop, SCR_W, 123, RGBA(8, 40, 80, 240));
    fill(0, (float)ytop, SCR_W, 1, RGBA(255, 255, 255, 140));
    text_draw(fs, 4, ytop + 9, "X digita  [] apaga  /\\ espaco  L shift  R teclas  START ok  O fecha", RGBA(190, 220, 255, 255));
    const char *plabel[3] = { "#+=", "\xE1\xE3\xE7", "abc" };
    float y0 = (float)ytop + 13;
    for (int r = 0; r < 5; r++) {
        int ncol = (r == 4) ? 5 : 10;
        float kx = 4;
        for (int c = 0; c < ncol; c++) {
            float kw = 44;
            if (r == 4) { const float ws[5] = { 70, 70, 200, 56, 56 }; kw = ws[c]; }
            int key = kb_key(r, c), sel = (r == kb.row && c == kb.col);
            unsigned int bg = sel ? RGBA(255, 226, 90, 255) : RGBA(30, 100, 170, 255);
            if ((key == K_SHIFT && kb.shift)) bg = sel ? RGBA(255, 226, 90, 255) : RGBA(60, 160, 90, 255);
            fill(kx, y0 + r * 22, kw - 2, 20, bg);
            char lab[8] = { 0 };
            if (key == K_SHIFT) strcpy(lab, "Aa");
            else if (key == K_PAGE) strcpy(lab, plabel[kb.page]);
            else if (key == K_SPACE) strcpy(lab, "SPACE");
            else if (key == K_BKSP) strcpy(lab, "Del");
            else if (key == K_ENTER) strcpy(lab, "OK");
            else { lab[0] = (char)key; }
            text_center(f, (int)(kx + (kw - 2) / 2), (int)(y0 + r * 22 + 14), lab, sel ? RGBA(20, 20, 20, 255) : WHITE);
            kx += kw;
        }
    }
}

/* ================================================================== salas / mundo */
typedef struct { int idx; Tex bg; Tex *props; unsigned char *grid; } Room;
static Room room;
static int prev_room = 0;
static int cam_ox, cam_oy;

static void unload_room(void) {
    free_tex(&room.bg);
    if (room.props) { for (int i = 0; i < ROOMS[room.idx].nprops; i++) free_tex(&room.props[i]); free(room.props); room.props = NULL; }
    if (room.grid) { free(room.grid); room.grid = NULL; }
}
static void music_for(int idx) {
    if (ROOMS[idx].music >= 0 && ROOMS[idx].music < NTRACKS) mus_want = ROOMS[idx].music;
}
static void load_room(int idx) {
    if (room.grid || room.props || room.bg.data) unload_room();
    const RoomDef *rd = &ROOMS[idx];
    room.idx = idx;
    load_img(rd->bg, &room.bg, -1);
    room.props = (Tex *)calloc(rd->nprops > 0 ? rd->nprops : 1, sizeof(Tex));
    for (int i = 0; i < rd->nprops; i++) load_img(PROPS[rd->prop0 + i].img, &room.props[i], -1);
    room.grid = (unsigned char *)malloc(rd->cols * rd->rows);
    fseek(pack, rd->grid_off, SEEK_SET);
    fread(room.grid, 1, rd->cols * rd->rows, pack);
    cam_ox = (SCR_W - rd->bw) / 2; cam_oy = (SCR_H - rd->bh) / 2;
    music_for(idx);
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

/* ================================================================== pinguim, sprites, efeitos */
enum { M_IDLE, M_WALK, M_DANCE, M_THROW };
typedef struct { float x, y, t; int dir, mode, released; } Player;
static Player pl;
static const int DIR_ROW[8]  = { 2, 1, 0, 1, 2, 3, 4, 3 };
static const int DIR_FLIP[8] = { 1, 1, 0, 0, 0, 0, 0, 1 };
static const int TH_SET[8]   = { 0, 0, 0, 0, 0, 1, 1, 1 };
static const int TH_FLIP[8]  = { 0, 0, 0, 1, 1, 1, 0, 0 };
#define RELEASE_T (19.0f / 24.0f)

static Tex walk_tex;
static int player_rgb = 0x14949f;
static Tex ring_tex, ball_tex, splat_tex, hud_tex, panel_tex, emo_tex[21];
typedef struct { Tex m[2], o[2]; int loaded; } SetTex;
static SetTex settex[3];

static void load_walk(void) { free_tex(&walk_tex); load_img(I_WALK, &walk_tex, (long)player_rgb); }
static void load_set(int s) {
    if (settex[s].loaded) return;
    const SetDef *d = &SETS[s];
    for (int t = 0; t < d->ntex && t < 2; t++) { load_img(d->imgm + t, &settex[s].m[t], -1); load_img(d->imgo + t, &settex[s].o[t], -1); }
    settex[s].loaded = 1;
}

typedef struct { float sx, sy, tx, ty, t, dur; int on; } Ball;
typedef struct { float x, y, t; int on; } Splat;
static Ball balls[8];
static Splat splats[8];

static void release_ball(void) {
    const RoomDef *rd = &ROOMS[room.idx];
    float a = pl.dir * PI_F / 4.0f, vx = cosf(a), vy = sinf(a);
    float dist = 240;
    if (vx > .01f) dist = fminf(dist, (rd->w - 20 - pl.x) / vx); else if (vx < -.01f) dist = fminf(dist, (pl.x - 20) / -vx);
    if (vy > .01f) dist = fminf(dist, (rd->h - 20 - pl.y) / vy); else if (vy < -.01f) dist = fminf(dist, (pl.y - 20) / -vy);
    if (dist < 40) dist = 40;
    for (int i = 0; i < 8; i++) if (!balls[i].on) {
        balls[i].on = 1; balls[i].sx = pl.x + vx * 14; balls[i].sy = pl.y + vy * 14;
        balls[i].tx = pl.x + vx * dist; balls[i].ty = pl.y + vy * dist; balls[i].t = 0;
        balls[i].dur = fmaxf(.35f, dist / 420.0f); break;
    }
}
static void update_fx(float dt) {
    for (int i = 0; i < 8; i++) {
        if (balls[i].on) {
            balls[i].t += dt;
            if (balls[i].t >= balls[i].dur) {
                balls[i].on = 0;
                for (int j = 0; j < 8; j++) if (!splats[j].on) { splats[j].on = 1; splats[j].x = balls[i].tx; splats[j].y = balls[i].ty; splats[j].t = 0; break; }
            }
        }
        if (splats[i].on) { splats[i].t += dt; if (splats[i].t >= .45f) splats[i].on = 0; }
    }
}
static void update_player_anim(float dt) {
    if (pl.mode == M_IDLE) return;
    pl.t += dt;
    if (pl.mode == M_THROW) {
        if (!pl.released && pl.t >= RELEASE_T) { pl.released = 1; release_ball(); }
        if (pl.t >= SETS[1].n / (float)SETS[1].fps) { pl.mode = M_IDLE; pl.t = 0; }
    }
}

static float cur_S(void) { return ROOMS[room.idx].s; }
static float cur_k(void) { return 0.5f * ROOMS[room.idx].u * ROOMS[room.idx].s; }

static void draw_walk(int frame, int row, int flip) {
    float k = cur_k(), S = cur_S();
    float cw = 144.0f, ax = 70.0f, ay = 127.8f;
    float sx = cam_ox + pl.x * S - ax * k, sy = cam_oy + pl.y * S - ay * k;
    float u0 = frame * WALK_CELL + 0.3f, u1 = (frame + 1) * WALK_CELL - 0.3f;
    float v0 = row * WALK_CELL + 0.3f, v1 = (row + 1) * WALK_CELL - 0.3f;
    if (flip) { float t = u0; u0 = u1; u1 = t; }
    bind(&walk_tex, GU_LINEAR);
    qt(floorf(sx + 0.5f), floorf(sy + 0.5f), cw * k, cw * k, u0, v0, u1, v1, WHITE);
}
static void draw_setf(int s, int f, int flip) {
    load_set(s);
    const SetDef *d = &SETS[s];
    float k = cur_k(), S = cur_S();
    int t = f / d->fpt, l = f % d->fpt, col = l % d->cols, row = l / d->cols;
    if (t >= d->ntex || t > 1) return;
    float ax = flip ? d->cw - d->ax : d->ax;
    float sx = cam_ox + pl.x * S - ax * k, sy = cam_oy + pl.y * S - d->ay * k;
    float u0 = col * d->fw + 0.3f, u1 = (col + 1) * d->fw - 0.3f;
    float v0 = row * d->fh + 0.3f, v1 = (row + 1) * d->fh - 0.3f;
    if (flip) { float tt = u0; u0 = u1; u1 = tt; }
    sx = floorf(sx + 0.5f); sy = floorf(sy + 0.5f);
    bind(&settex[s].m[t], GU_LINEAR);
    qt(sx, sy, d->cw * k, d->ch * k, u0, v0, u1, v1, rgb_to_abgr(player_rgb, 255));
    bind(&settex[s].o[t], GU_LINEAR);
    qt(sx, sy, d->cw * k, d->ch * k, u0, v0, u1, v1, WHITE);
}

/* ================================================================== chat, balão, emoji */
static char chat[84], btxt[84], pname[20];
static int bubble_vis = 0, bubble_emo = -1;
static float bubble_t = 0, bubble_dur = 0;

static void chat_submit(void) {
    char tmp[84]; int n = 0, sp = 1;
    for (int i = 0; chat[i] && n < 80; i++) {
        unsigned char c = (unsigned char)chat[i];
        if (c == ' ' || c == '\t') { if (!sp) tmp[n++] = ' '; sp = 1; } else { tmp[n++] = (char)c; sp = 0; }
    }
    while (n > 0 && tmp[n - 1] == ' ') n--;
    tmp[n] = 0; chat[0] = 0;
    if (!n) return;
    strcpy(btxt, tmp); bubble_emo = -1; bubble_vis = 1; bubble_t = 0; bubble_dur = 3.5f + n * 0.07f;
}
static void say_emoji(int i) { bubble_emo = i; bubble_vis = 1; bubble_t = 0; bubble_dur = 4.2f; btxt[0] = 0; }

#define BS 0.62f
/* quebra o texto em linhas (início/tamanho); devolve nº de linhas */
static int wrap_text(const Font *f, const char *s, int maxw, int *st, int *ln, int maxl) {
    int n = 0, len = (int)strlen(s), i = 0;
    while (i < len && n < maxl) {
        int j = i, last_sp = -1;
        while (j < len) {
            if (s[j] == ' ') last_sp = j;
            if (text_wn(f, s + i, j - i + 1) > maxw && j > i) {
                if (last_sp > i) j = last_sp;
                break;
            }
            j++;
        }
        st[n] = i; ln[n] = j - i; n++;
        i = j; if (i < len && s[i] == ' ') i++;
    }
    return n;
}
static void draw_bubble(void) {
    const Font *f = font_sz(13);
    const RoomDef *rd = &ROOMS[room.idx];
    float S = rd->s, su = S * rd->u;
    int emo = bubble_emo >= 0;
    int st[8], ln[8], nl = 0;
    float w, h;
    if (emo) { w = 105.0f * BS; h = 70.4f * BS; }
    else {
        int maxw = (int)((224.0f - 2 * 16.9f) * BS);
        nl = wrap_text(f, btxt, maxw, st, ln, 8);
        int mw = 10;
        for (int i = 0; i < nl; i++) { int tw = text_wn(f, btxt + st[i], ln[i]); if (tw > mw) mw = tw; }
        w = mw + 2 * 16.9f * BS; h = nl * 21.0f * BS + (15.9f + 13.5f) * BS;
    }
    float px = cam_ox + pl.x * S, base = cam_oy + pl.y * S - 68.8f * su;
    float half = w / 2, x = clampf(px, half + 4, SCR_W - half - 4);
    float left = x - half, top = base - h;
    float sw = 2.9f * BS, r = 11.5f * BS;
    float hu = half / BS, want = (px - x) / BS + (emo ? 14.6f : 18.5f);
    float tx = fmaxf(-hu + 18, fminf(want, hu - 27.5f));
    float xl = left + w / 2 + tx * BS + sw / 2, xr = xl + 16 * BS;
    float y1 = top + h - sw / 2, tip = y1 + (18.5f - 2.9f) * BS;
    unsigned int fillc = RGBA(255, 255, 255, 194), linec = RGBA(160, 160, 160, 240);
    /* corpo + seta */
    float p[48 * 2]; int n = rrect_pts(p, left + sw / 2, top + sw / 2, w - sw, h - sw, r);
    fan(p, n, fillc);
    tri(xl, y1, xr, y1, xl, tip, fillc);
    /* contorno único: corpo + seta (a base entre os cantos inferiores é substituída pela seta) */
    for (int i = 0; i < n; i++) {
        if (i == 11) continue;                      /* trecho da base */
        int j = (i + 1) % n;
        seg(p[i * 2], p[i * 2 + 1], p[j * 2], p[j * 2 + 1], sw, linec);
    }
    seg(p[11 * 2], p[11 * 2 + 1], xr, y1, sw, linec);
    seg(xr, y1, xl, tip, sw, linec);
    seg(xl, tip, xl, y1, sw, linec);
    seg(xl, y1, p[12 * 2], p[12 * 2 + 1], sw, linec);
    /* conteúdo */
    if (emo) {
        const Tex *e = &emo_tex[bubble_emo];
        float dw = e->w * 1.65f * BS, dh = e->h * 1.65f * BS;
        bind(e, GU_LINEAR);
        qt(floorf(left + (105.0f / 2 - e->w * 1.65f / 2) * BS), floorf(top + (35.2f - e->h * 1.65f / 2) * BS), dw, dh, 0, 0, (float)e->w, (float)e->h, WHITE);
    } else {
        for (int i = 0; i < nl; i++) {
            char tmp[84]; int L = ln[i]; memcpy(tmp, btxt + st[i], L); tmp[L] = 0;
            text_center(f, (int)(left + w / 2), (int)(top + 15.9f * BS + i * 21.0f * BS + f->asc), tmp, RGBA(17, 17, 17, 255));
        }
    }
}

/* ================================================================== HUD (toolbar) */
static int hud_x, hud_y, hud_w, hud_h;
static void hud_layout(void) {
    hud_w = ROOMS[room.idx].bw;
    hud_h = (int)(hud_tex.h * (float)hud_w / hud_tex.w + 0.5f);
    hud_x = (SCR_W - hud_w) / 2; hud_y = SCR_H - hud_h;
}
static void draw_hud(int typing) {
    hud_layout();
    draw_tex(&hud_tex, (float)hud_x, (float)hud_y, (float)hud_w, (float)hud_h, WHITE, GU_LINEAR);
    /* campo de texto do chat */
    const Font *f = font_sz(12);
    int fx = hud_x + (int)(hud_w * 0.29f), fy = hud_y + (int)(hud_h * 0.33f);
    int fw = (int)(hud_w * 0.41f), fh = (int)(hud_h * 0.5f);
    sceGuScissor(fx, fy, fx + fw, fy + fh);
    int tw = text_w(f, chat), pad = 3;
    int tx = fx + pad;
    if (tw > fw - 2 * pad - 4) tx = fx + fw - pad - 4 - tw;
    int base = fy + fh / 2 + f->asc / 2;
    text_draw(f, tx, base, chat, WHITE);
    if (typing && ((int)(sceKernelGetSystemTimeWide() / 400000) & 1)) fill((float)(tx + tw + 1), (float)(fy + 2), 1, (float)(fh - 4), WHITE);
    sceGuScissor(0, 0, SCR_W, SCR_H);
}

/* ================================================================== estado global do jogo */
enum { S_LOGIN, S_CREATOR, S_GAME };
static int state = S_LOGIN;
static int emoji_open = 0, emoji_sel = 0, menu_open = 0, menu_sel = 0, help_open = 0;
static int creator_from_game = 0;

static void enter_room(int idx, float x, float y, int dir) {
    prev_room = room.idx;
    load_room(idx);
    pl.x = x; pl.y = y; pl.dir = dir & 7; pl.t = 0; pl.mode = M_IDLE; pl.released = 0;
    snap_walkable(&pl.x, &pl.y);
    for (int i = 0; i < 8; i++) { balls[i].on = 0; splats[i].on = 0; }
    bubble_vis = 0; emoji_open = 0;
}
static void check_doors(void) {
    const RoomDef *rd = &ROOMS[room.idx];
    for (int i = 0; i < rd->ndoors; i++) {
        const DoorDef *d = &DOORS[rd->door0 + i];
        if (pl.x >= d->r[0] && pl.x <= d->r[2] && pl.y >= d->r[1] && pl.y <= d->r[3]) {
            if (d->to == -2) {
                const int *b = d->bk + 6;
                if (prev_room == ROOM_VILLAGE) b = d->bk; else if (prev_room == ROOM_RINK) b = d->bk + 3;
                enter_room(prev_room, (float)b[0], (float)b[1], b[2]);
            } else enter_room(d->to, (float)d->sx, (float)d->sy, d->dir);
            return;
        }
    }
}

static void start_game(void) {
    load_walk();
    for (int i = 0; i < 3; i++) load_set(i);   /* evita carregar no meio de um quadro */
    memset(&pl, 0, sizeof(pl));
    if (room.grid || room.props) unload_room();
    memset(&room, 0, sizeof(room)); room.idx = ROOM_TOWN;
    load_room(ROOM_TOWN);
    pl.x = START_X; pl.y = START_Y; pl.dir = 2;
    snap_walkable(&pl.x, &pl.y);
    prev_room = ROOM_TOWN;
    bubble_vis = 0; emoji_open = menu_open = help_open = 0; chat[0] = 0; kb.active = 0;
    state = S_GAME;
}

/* ---------------------------------------------------------------- jogo: atualizar */
static void update_game(float dt) {
    const RoomDef *rd = &ROOMS[room.idx];
    int busy = kb.active || emoji_open || menu_open || help_open;
    if (kb.active) {
        int r = kb_update();
        if (r == 1) chat_submit();
    } else if (emoji_open) {
        if (in.nav & PSP_CTRL_LEFT) emoji_sel = (emoji_sel % 3 == 0) ? emoji_sel + 2 : emoji_sel - 1;
        if (in.nav & PSP_CTRL_RIGHT) emoji_sel = (emoji_sel % 3 == 2) ? emoji_sel - 2 : emoji_sel + 1;
        if (in.nav & PSP_CTRL_UP) emoji_sel = (emoji_sel + 18) % 21;
        if (in.nav & PSP_CTRL_DOWN) emoji_sel = (emoji_sel + 3) % 21;
        if (in.pressed & PSP_CTRL_CROSS) { say_emoji(emoji_sel); emoji_open = 0; }
        if (in.pressed & (PSP_CTRL_CIRCLE | PSP_CTRL_SQUARE)) emoji_open = 0;
    } else if (menu_open) {
        if (in.nav & (PSP_CTRL_UP | PSP_CTRL_DOWN)) menu_sel = 1 - menu_sel;
        if (in.pressed & (PSP_CTRL_CIRCLE | PSP_CTRL_START)) menu_open = 0;
        if (in.pressed & PSP_CTRL_CROSS) {
            menu_open = 0;
            if (menu_sel == 0) { creator_open(1); state = S_CREATOR; }
            else { save.session[0] = 0; save_write(); cur_acc = NULL; login_open(1); }
        }
    } else if (help_open) {
        if (in.pressed & (PSP_CTRL_CIRCLE | PSP_CTRL_CROSS | PSP_CTRL_SELECT)) help_open = 0;
    } else {
        if (in.pressed & PSP_CTRL_SQUARE) { emoji_open = 1; }
        if (in.pressed & PSP_CTRL_CIRCLE) { if (pl.mode == M_DANCE) { pl.mode = M_IDLE; pl.t = 0; } else { pl.mode = M_DANCE; pl.dir = 2; pl.t = 0; } }
        if (in.pressed & PSP_CTRL_CROSS) { if (pl.mode != M_THROW) { pl.mode = M_THROW; pl.t = 0; pl.released = 0; } }
        if (in.pressed & PSP_CTRL_TRIANGLE) kb_open(chat, 80, 0);
        if (in.pressed & PSP_CTRL_START) { menu_open = 1; menu_sel = 0; }
        if (in.pressed & PSP_CTRL_SELECT) help_open = 1;
    }
    if (!busy && !kb.active) {
        float ax = 0, ay = 0;
        if (in.held & PSP_CTRL_LEFT)  ax -= 1;
        if (in.held & PSP_CTRL_RIGHT) ax += 1;
        if (in.held & PSP_CTRL_UP)    ay -= 1;
        if (in.held & PSP_CTRL_DOWN)  ay += 1;
        if (abs(in.lx) > 35 || abs(in.ly) > 35) { ax = in.lx / 128.0f; ay = in.ly / 128.0f; }
        float len = sqrtf(ax * ax + ay * ay);
        if (len > 1.0f) { ax /= len; ay /= len; len = 1.0f; }
        if (len > 0.1f) {
            if (pl.mode != M_WALK) { pl.mode = M_WALK; pl.t = 0; }
            pl.dir = ((int)floorf(atan2f(ay, ax) / (PI_F / 4.0f) + 0.5f) + 8) % 8;
            float step = 230.0f * rd->u * dt;
            float nx = pl.x + ax * step, ny = pl.y + ay * step;
            if (walkable(nx, ny)) { pl.x = nx; pl.y = ny; }
            else if (walkable(nx, pl.y)) pl.x = nx;
            else if (walkable(pl.x, ny)) pl.y = ny;
        } else if (pl.mode == M_WALK) { pl.mode = M_IDLE; pl.t = 0; }
    }
    update_player_anim(dt);
    update_fx(dt);
    if (bubble_vis) { bubble_t += dt; if (bubble_t >= bubble_dur) bubble_vis = 0; }
    check_doors();
}

/* ---------------------------------------------------------------- jogo: desenhar */
static void draw_game(void) {
    const RoomDef *rd = &ROOMS[room.idx];
    float S = rd->s;
    fill(0, 0, SCR_W, SCR_H, RGB(14, 94, 168));
    draw_tex(&room.bg, (float)cam_ox, (float)cam_oy, (float)room.bg.w, (float)room.bg.h, WHITE, GU_LINEAR);
    /* anel azul + sombra */
    float rw = 57.0f * S * rd->u, rh = 33.5f * S * rd->u;
    draw_tex(&ring_tex, floorf(cam_ox + pl.x * S - rw / 2 + .5f), floorf(cam_oy + pl.y * S - rh / 2 + .5f), floorf(rw + .5f), floorf(rh + .5f), WHITE, GU_LINEAR);
    /* pinguim */
    if (pl.mode == M_DANCE) draw_setf(0, ((int)(pl.t * SETS[0].fps)) % SETS[0].n, 0);
    else if (pl.mode == M_THROW) { int s = 1 + TH_SET[pl.dir]; int f = (int)(pl.t * SETS[s].fps); if (f > SETS[s].n - 1) f = SETS[s].n - 1; draw_setf(s, f, TH_FLIP[pl.dir]); }
    else draw_walk(pl.mode == M_WALK ? ((int)(pl.t * 25.0f) % 8) : 0, DIR_ROW[pl.dir], DIR_FLIP[pl.dir]);
    /* bolas de neve e respingos */
    for (int i = 0; i < 8; i++) if (balls[i].on) {
        float u = fminf(1.0f, balls[i].t / balls[i].dur);
        float gx = balls[i].sx + (balls[i].tx - balls[i].sx) * u, gy = balls[i].sy + (balls[i].ty - balls[i].sy) * u;
        float z = sinf(PI_F * u) * 55.0f + 30.0f * (1 - u), bs = fmaxf(8.0f, 14.0f * S * 1.8f);
        draw_tex(&ball_tex, cam_ox + gx * S - bs / 2, cam_oy + (gy - z) * S - bs / 2, bs, bs, WHITE, GU_LINEAR);
    }
    for (int i = 0; i < 8; i++) if (splats[i].on) {
        float u = splats[i].t / .45f, sz = (22.0f + 30.0f * u) * S * 1.3f;
        draw_tex(&splat_tex, cam_ox + splats[i].x * S - sz / 2, cam_oy + splats[i].y * S - sz / 2, sz, sz, RGBA(255, 255, 255, (int)(255 * (1 - u * u))), GU_LINEAR);
    }
    /* móveis na frente do pinguim */
    for (int i = 0; i < rd->nprops; i++) {
        const PropDef *p = &PROPS[rd->prop0 + i];
        float den = p->b[2] - p->b[0]; if (den == 0) den = 1;
        float t = clampf((pl.x - p->b[0]) / den, 0, 1);
        if (pl.y < p->b[1] + (p->b[3] - p->b[1]) * t && room.props[i].data)
            draw_tex(&room.props[i], floorf(cam_ox + p->x * S + .5f), floorf(cam_oy + p->y * S + .5f), (float)room.props[i].w, (float)room.props[i].h, WHITE, GU_LINEAR);
    }
    /* nome do jogador */
    {
        const Font *f = font_sz(10);
        int cx = (int)(cam_ox + pl.x * S), by = (int)(cam_oy + (pl.y + 33.5f * rd->u / 2 + 4) * S) + f->asc + 1;
        text_center(f, cx + 1, by + 1, pname, RGBA(255, 255, 255, 150));
        text_center(f, cx, by, pname, RGBA(27, 27, 27, 255));
    }
    if (bubble_vis) draw_bubble();
    draw_hud(kb.active);

    /* painel de emojis */
    if (emoji_open) {
        float pw = fminf(hud_w * 0.185f, (SCR_H - hud_h - 12) * 0.4448f), ph = pw * 281.0f / 125.0f;
        float px = hud_x + hud_w * 0.05f, py = hud_y - ph + 2;
        draw_tex(&panel_tex, floorf(px), floorf(py), floorf(pw), floorf(ph), WHITE, GU_LINEAR);
        int r = emoji_sel / 3, c = emoji_sel % 3;
        float cx = 23 + 40 * c, cy = 22 + 40 * r;
        frame_rect(px + (cx - 19) / 125.0f * pw, py + (cy - 19) / 281.0f * ph, 38.0f / 125.0f * pw, 38.0f / 281.0f * ph, 1.5f, RGBA(255, 226, 90, 255));
    }
    /* menu da engrenagem */
    if (menu_open) {
        const Font *f = font_sz(12);
        float mw = 142, mh = 76, mx = hud_x + hud_w - mw - 2, my = hud_y - mh - 6;
        fill_rrect(mx, my, mw, mh, 6, RGB(11, 91, 168));
        float p[48 * 2]; int n = rrect_pts(p, mx, my, mw, mh, 6);
        for (int i = 0; i < n; i++) { int j = (i + 1) % n; seg(p[i * 2], p[i * 2 + 1], p[j * 2], p[j * 2 + 1], 2, WHITE); }
        text_center(f, (int)(mx + mw / 2), (int)my + 15, pname, RGB(255, 227, 90));
        const char *items[2] = { "Change penguin color", "Log out" };
        for (int i = 0; i < 2; i++) {
            float by = my + 22 + i * 24;
            fill_rrect(mx + 8, by, mw - 16, 20, 5, i == menu_sel ? RGB(255, 226, 90) : RGB(20, 110, 190));
            text_center(f, (int)(mx + mw / 2), (int)by + 14, items[i], i == menu_sel ? RGB(20, 20, 20) : WHITE);
        }
    }
    if (kb.active) kb_draw(hud_y - 123);
    if (help_open) {
        const Font *f = font_sz(12);
        fill(30, 20, 420, 200, RGBA(0, 20, 50, 235)); frame_rect(30, 20, 420, 200, 2, WHITE);
        const char *L[] = { "CONTROLES", "Analogico / direcional : andar", "X : jogar bola de neve", "O : dancar (de novo para parar)",
                            "[] : painel de emojis", "/\\ : teclado - escrever no chat", "START : menu (trocar cor / sair)", "SELECT : esta ajuda", "No teclado: START envia, O fecha", NULL };
        for (int i = 0; L[i]; i++) text_draw(f, 44, 40 + i * 19, L[i], i == 0 ? RGB(255, 227, 90) : WHITE);
    }
}

/* ================================================================== criador de cor (roda de cores) */
static Tex wheel_tex, wmask_tex;
static int cr_sel = 0, cr_custom = 0, cr_rgb[3] = { 45, 46, 47 }, cr_ch = 0, cr_edit = 0;
static unsigned int cr_color(void) {
    if (cr_custom) return ((unsigned)cr_rgb[0] << 16) | ((unsigned)cr_rgb[1] << 8) | (unsigned)cr_rgb[2];
    return (unsigned)COLORS[cr_sel].rgb;
}
static void creator_open(int from_game) {
    creator_from_game = from_game; cr_custom = 0; cr_edit = 0;
    cr_sel = 0;
    for (int i = 0; i < NCOLORS; i++) if (COLORS[i].rgb == player_rgb) cr_sel = i;
}
static void creator_move(int dx, int dy) {
    int best = -1; float bd = 1e9f;
    const ColorDef *c0 = &COLORS[cr_sel];
    for (int i = 0; i < NCOLORS; i++) {
        if (i == cr_sel) continue;
        float ddx = (float)(COLORS[i].x - c0->x), ddy = (float)(COLORS[i].y - c0->y);
        float along = ddx * dx + ddy * dy, side = fabsf(dx ? ddy : ddx);
        if (along <= 3) continue;
        float score = along + side * 1.6f;
        if (score < bd) { bd = score; best = i; }
    }
    if (best >= 0) cr_sel = best;
}
/* devolve 1 quando o jogador confirma */
static int update_creator(float dt) {
    if (cr_edit) {
        if (in.nav & PSP_CTRL_UP) cr_ch = (cr_ch + 2) % 3;
        if (in.nav & PSP_CTRL_DOWN) cr_ch = (cr_ch + 1) % 3;
        int step = (in.held & PSP_CTRL_LTRIGGER) ? 1 : 5;
        if (in.nav & PSP_CTRL_LEFT) cr_rgb[cr_ch] = clampi(cr_rgb[cr_ch] - step, 0, 255);
        if (in.nav & PSP_CTRL_RIGHT) cr_rgb[cr_ch] = clampi(cr_rgb[cr_ch] + step, 0, 255);
        if (in.pressed & PSP_CTRL_CROSS) { cr_custom = 1; cr_edit = 0; }
        if (in.pressed & PSP_CTRL_CIRCLE) cr_edit = 0;
        return 0;
    }
    if (in.nav & PSP_CTRL_LEFT) { creator_move(-1, 0); cr_custom = 0; }
    if (in.nav & PSP_CTRL_RIGHT) { creator_move(1, 0); cr_custom = 0; }
    if (in.nav & PSP_CTRL_UP) { creator_move(0, -1); cr_custom = 0; }
    if (in.nav & PSP_CTRL_DOWN) { creator_move(0, 1); cr_custom = 0; }
    if (in.pressed & PSP_CTRL_LTRIGGER) { cr_sel = (cr_sel + NCOLORS - 1) % NCOLORS; cr_custom = 0; }
    if (in.pressed & PSP_CTRL_RTRIGGER) { cr_sel = (cr_sel + 1) % NCOLORS; cr_custom = 0; }
    if (in.pressed & PSP_CTRL_TRIANGLE) {
        unsigned c = cr_color(); cr_rgb[0] = (c >> 16) & 255; cr_rgb[1] = (c >> 8) & 255; cr_rgb[2] = c & 255; cr_edit = 1; cr_ch = 0;
    }
    return (in.pressed & (PSP_CTRL_CROSS | PSP_CTRL_START)) ? 1 : 0;
}
static void draw_creator(void) {
    fill(0, 0, SCR_W, SCR_H, RGB(17, 122, 208));
    fill(0, 0, SCR_W, 26, RGB(9, 102, 192));
    fill(0, 26, SCR_W, 1, RGBA(0, 0, 0, 40));
    text_center(font_sz(14), SCR_W / 2, 19, "CREATE YOUR PENGUIN", WHITE);
    text_right(font_sz(9), SCR_W - 4, 18, "/\\ cor personalizada", RGBA(210, 235, 255, 255));
    float ww = (float)wheel_tex.w, wh = (float)wheel_tex.h;
    float wx = floorf((SCR_W - ww) / 2), wy = 31;
    draw_tex(&wheel_tex, wx, wy, ww, wh, WHITE, GU_LINEAR);
    draw_tex(&wmask_tex, wx, wy, ww, wh, rgb_to_abgr(cr_color(), 255), GU_LINEAR);
    if (!cr_custom) {
        float cx = wx + COLORS[cr_sel].x * WHEEL_SCALE, cy = wy + COLORS[cr_sel].y * WHEEL_SCALE, R = 23.5f * WHEEL_SCALE;
        for (int i = 0; i < 24; i++) {
            float a0 = i * PI_F / 12, a1 = (i + 1) * PI_F / 12;
            seg(cx + cosf(a0) * R, cy + sinf(a0) * R, cx + cosf(a1) * R, cy + sinf(a1) * R, 1.8f, WHITE);
        }
    }
    /* botão "Create your Penguin" */
    float bx = (SCR_W - 220) / 2.0f, by = wy + wh + 5;
    fill_rrect(bx, by + 2, 220, 24, 6, RGB(11, 95, 138));
    fill_rrect(bx, by, 220, 24, 6, RGB(15, 111, 156));
    fill_rrect(bx + 1.5f, by + 1.5f, 217, 12, 5, RGB(63, 208, 238));
    fill_rrect(bx + 1.5f, by + 11, 217, 11.5f, 5, RGB(27, 159, 202));
    text_center(font_sz(11), SCR_W / 2, (int)by + 16, "CREATE YOUR PENGUIN", WHITE);
    if (cr_edit) {
        fill(110, 60, 260, 130, RGBA(5, 30, 70, 240)); frame_rect(110, 60, 260, 130, 2, WHITE);
        const char *nm[3] = { "R", "G", "B" };
        for (int i = 0; i < 3; i++) {
            float y = 76 + i * 28;
            text_draw(font_sz(12), 122, (int)y + 11, nm[i], i == cr_ch ? RGB(255, 227, 90) : WHITE);
            fill(142, y, 150, 12, RGB(40, 60, 100));
            fill(142, y, 150.0f * cr_rgb[i] / 255.0f, 12, i == 0 ? RGB(230, 60, 60) : i == 1 ? RGB(60, 200, 80) : RGB(70, 110, 240));
            if (i == cr_ch) frame_rect(141, y - 1, 152, 14, 1, RGB(255, 227, 90));
            char b[8]; sprintf(b, "%d", cr_rgb[i]); text_draw(font_sz(12), 300, (int)y + 11, b, WHITE);
        }
        unsigned c = ((unsigned)cr_rgb[0] << 16) | ((unsigned)cr_rgb[1] << 8) | (unsigned)cr_rgb[2];
        fill(122, 164, 40, 18, rgb_to_abgr(c, 255));
        text_draw(font_sz(9), 170, 176, "X ok   O cancela   L = passo fino", WHITE);
    }
}

/* ================================================================== login */
static Tex lbg_tex, lbtn_tex[3], cbx_tex[2], lnote_tex;
typedef struct { char user[20], pass[44], conf[44], msg[96]; int mode, remName, remPass, focus, down; float down_t; } Login;
static Login lg;
enum { F_USER, F_PASS, F_CONF, F_CBNAME, F_CBPASS, F_BTN, F_FORGOT, F_SWITCH };
static int lg_order(int *o) {
    int n = 0;
    o[n++] = F_USER; o[n++] = F_PASS;
    if (lg.mode == 1) o[n++] = F_CONF; else o[n++] = F_CBNAME;
    o[n++] = F_CBPASS; o[n++] = F_BTN;
    if (lg.mode == 0) o[n++] = F_FORGOT;
    o[n++] = F_SWITCH;
    return n;
}
static void login_open(int force) {
    lg.mode = 0; lg.remName = 0; lg.remPass = 1; lg.focus = 0; lg.msg[0] = 0; lg.pass[0] = 0; lg.conf[0] = 0; lg.user[0] = 0;
    if (save.last[0]) { strncpy(lg.user, save.last, 16); lg.user[16] = 0; lg.remName = 1; }
    (void)force; cur_acc = NULL;
    state = S_LOGIN; kb.active = 0;
}
static void login_finish(Acc *a, int keepName) {
    if (lg.remPass) strcpy(save.session, a->name); else save.session[0] = 0;
    if (keepName || lg.mode == 1) strcpy(save.last, a->name); else save.last[0] = 0;
    save_write();
    cur_acc = a;
}
static void login_submit(void) {
    lg.msg[0] = 0;
    char name[20]; int n = 0, sp = 1;
    for (int i = 0; lg.user[i] && n < 16; i++) {
        if (lg.user[i] == ' ') { if (!sp) name[n++] = ' '; sp = 1; } else { name[n++] = lg.user[i]; sp = 0; }
    }
    while (n > 0 && name[n - 1] == ' ') n--;
    name[n] = 0;
    if (lg.mode == 1) {
        if (n < 3) { strcpy(lg.msg, "Penguin name: at least 3 characters."); return; }
        for (int i = 0; i < n; i++) {
            char c = name[i];
            if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == ' ' || c == '_' || c == '.' || c == '-')) {
                strcpy(lg.msg, "Use only letters, numbers, spaces, - _ ."); return; }
        }
        if (strlen(lg.pass) < 4) { strcpy(lg.msg, "Password: at least 4 characters."); return; }
        if (strcmp(lg.pass, lg.conf) != 0) { strcpy(lg.msg, "The passwords don't match."); return; }
        if (acc_find(name)) { strcpy(lg.msg, "That penguin name is already taken."); return; }
        Acc *slot = NULL;
        for (int i = 0; i < 8; i++) if (!save.acc[i].used) { slot = &save.acc[i]; break; }
        if (!slot) { strcpy(lg.msg, "No room for more penguins."); return; }
        memset(slot, 0, sizeof(*slot)); strcpy(slot->name, name);
        slot->salt = (unsigned int)(sceKernelGetSystemTimeWide() ^ (unsigned int)rand() * 2654435761u);
        hash_pw(slot->salt, lg.pass, &slot->h1, &slot->h2);
        slot->color = -1; slot->used = 1;
        login_finish(slot, 1);
    } else {
        if (!n || !lg.pass[0]) { strcpy(lg.msg, "Enter your name and password."); return; }
        Acc *a = acc_find(name);
        if (!a) { strcpy(lg.msg, "No penguin with that name."); return; }
        unsigned int h1, h2; hash_pw(a->salt, lg.pass, &h1, &h2);
        if (h1 != a->h1 || h2 != a->h2) { strcpy(lg.msg, "Wrong password."); return; }
        login_finish(a, lg.remName);
    }
}
/* devolve 1 quando logou */
static int update_login(float dt) {
    int ord[8], n = lg_order(ord);
    if (lg.down) { lg.down_t += dt; if (lg.down_t > 0.12f) lg.down = 0; }
    if (kb.active) {
        int r = kb_update();
        if (r == 1) {
            int f = ord[lg.focus];
            if (f == F_USER) lg.focus++;
            else if ((f == F_PASS && lg.mode == 0) || f == F_CONF) { login_submit(); if (cur_acc) return 1; }
            else lg.focus++;
        }
        return 0;
    }
    if (in.nav & PSP_CTRL_UP) lg.focus = (lg.focus + n - 1) % n;
    if (in.nav & PSP_CTRL_DOWN) lg.focus = (lg.focus + 1) % n;
    if (lg.focus >= n) lg.focus = 0;
    int f = ord[lg.focus];
    if (in.pressed & PSP_CTRL_START) { lg.down = 1; lg.down_t = 0; login_submit(); return cur_acc ? 1 : 0; }
    if (in.pressed & PSP_CTRL_CROSS) {
        if (f == F_USER) kb_open(lg.user, 16, 0);
        else if (f == F_PASS) kb_open(lg.pass, 40, 1);
        else if (f == F_CONF) kb_open(lg.conf, 40, 1);
        else if (f == F_CBNAME) lg.remName = !lg.remName;
        else if (f == F_CBPASS) lg.remPass = !lg.remPass;
        else if (f == F_BTN) { lg.down = 1; lg.down_t = 0; login_submit(); return cur_acc ? 1 : 0; }
        else if (f == F_FORGOT) strcpy(lg.msg, "Passwords stay only on this PSP. Create a new penguin if you forgot yours.");
        else if (f == F_SWITCH) { lg.mode = 1 - lg.mode; lg.pass[0] = 0; lg.conf[0] = 0; lg.msg[0] = 0; lg.focus = 0; }
    }
    return 0;
}
static void ltext(int sz, const char *s, float x, float y, int align, unsigned int col) {
    const Font *f = font_sz(sz);
    float K = LOGIN_K; int ox = (SCR_W - lbg_tex.w) / 2, oy = (SCR_H - lbg_tex.h) / 2;
    int px = ox + (int)(x * K), py = oy + (int)(y * K) + f->asc / 2;
    if (align == 'r') text_right(f, px, py, s, col); else if (align == 'c') text_center(f, px, py, s, col); else text_draw(f, px, py, s, col);
}
static void draw_login_input(const char *txt, int masked, float sx, float sy, int focused, int typing) {
    float K = LOGIN_K; int ox = (SCR_W - lbg_tex.w) / 2, oy = (SCR_H - lbg_tex.h) / 2;
    float x = ox + sx * K, y = oy + sy * K, w = 440 * K, h = 60 * K;
    fill(x, y, w, h, RGB(0, 0, 0)); fill(x + 1, y + 1, w - 2, h - 2, WHITE);
    if (focused) frame_rect(x - 2, y - 2, w + 4, h + 4, 1.5f, RGB(255, 226, 90));
    char tmp[48]; int n = (int)strlen(txt); if (n > 44) n = 44;
    if (masked) { memset(tmp, '*', n); tmp[n] = 0; } else { memcpy(tmp, txt, n); tmp[n] = 0; }
    const Font *f = font_sz(11);
    int tw = text_w(f, tmp), tx = (int)x + 3;
    int maxw = (int)w - 8; if (tw > maxw) tx = (int)x + (int)w - 4 - tw;
    sceGuScissor((int)x + 1, (int)y, (int)(x + w) - 1, (int)(y + h));
    text_draw(f, tx, (int)(y + h / 2) + f->asc / 2, tmp, RGB(0, 0, 0));
    if (typing && ((int)(sceKernelGetSystemTimeWide() / 400000) & 1)) fill((float)(tx + tw + 1), y + 3, 1, h - 6, RGB(0, 0, 0));
    sceGuScissor(0, 0, SCR_W, SCR_H);
}
static void draw_login(void) {
    int ord[8], n = lg_order(ord), foc = ord[lg.focus < n ? lg.focus : 0];
    float K = LOGIN_K; int ox = (SCR_W - lbg_tex.w) / 2, oy = (SCR_H - lbg_tex.h) / 2;
    fill(0, 0, SCR_W, SCR_H, RGB(10, 91, 168));
    draw_tex(&lbg_tex, (float)ox, (float)oy, (float)lbg_tex.w, (float)lbg_tex.h, WHITE, GU_LINEAR);
    int create = lg.mode == 1;
    ltext(9, "Penguin Name:", 564, 143, 'r', RGB(0, 0, 0));
    draw_login_input(lg.user, 0, 576, 113, foc == F_USER, kb.active && foc == F_USER);
    ltext(9, "Password:", 564, 228, 'r', RGB(0, 0, 0));
    draw_login_input(lg.pass, 1, 576, 198, foc == F_PASS, kb.active && foc == F_PASS);
    if (create) {
        ltext(9, "Confirm:", 564, 313, 'r', RGB(0, 0, 0));
        draw_login_input(lg.conf, 1, 576, 283, foc == F_CONF, kb.active && foc == F_CONF);
    } else {
        float cs = (float)cbx_tex[0].w;
        draw_tex(&cbx_tex[lg.remName], ox + 530 * K - cs / 2, oy + 312 * K - cs / 2, cs, cs, WHITE, GU_LINEAR);
        if (foc == F_CBNAME) frame_rect(ox + 530 * K - cs / 2 - 2, oy + 312 * K - cs / 2 - 2, cs + 4, cs + 4, 1.5f, RGB(255, 226, 90));
        ltext(9, "Remember me on this computer", 565, 317, 'l', RGB(0, 0, 0));
    }
    float cs = (float)cbx_tex[0].w;
    draw_tex(&cbx_tex[lg.remPass], ox + 530 * K - cs / 2, oy + 384 * K - cs / 2, cs, cs, WHITE, GU_LINEAR);
    if (foc == F_CBPASS) frame_rect(ox + 530 * K - cs / 2 - 2, oy + 384 * K - cs / 2 - 2, cs + 4, cs + 4, 1.5f, RGB(255, 226, 90));
    ltext(9, "Remember my password", 565, 389, 'l', RGB(0, 0, 0));
    draw_tex(&lnote_tex, ox + 1046 * K, oy + 458 * K, (float)lnote_tex.w, (float)lnote_tex.h, WHITE, GU_LINEAR);
    int bi = lg.down ? 2 : 0;
    draw_tex(&lbtn_tex[bi], ox + 601 * K, oy + 444 * K, (float)lbtn_tex[bi].w, (float)lbtn_tex[bi].h, WHITE, GU_LINEAR);
    if (foc == F_BTN) frame_rect(ox + 601 * K - 2, oy + 444 * K - 2, lbtn_tex[0].w + 4.0f, lbtn_tex[0].h + 4.0f, 1.5f, RGB(255, 226, 90));
    ltext(13, create ? "Create" : "Login", 760, 497, 'c', WHITE);
    ltext(9, lg.msg, 760, 590, 'c', RGB(255, 227, 90));
    if (!create) {
        ltext(11, "Forgot your password?", 760, 650, 'c', foc == F_FORGOT ? RGB(255, 226, 90) : WHITE);
    }
    ltext(10, create ? "Already have a penguin?" : "Don't have a penguin?", 760, 735, 'c', RGB(0, 0, 0));
    ltext(10, create ? "Log in" : "Create a free account now", 760, 775, 'c', foc == F_SWITCH ? RGB(255, 226, 90) : WHITE);
    ltext(13, "Club Penguin Rules", 760, 865, 'c', WHITE);
    if (kb.active) kb_draw(SCR_H - 123);
    else text_draw(font_sz(9), 3, SCR_H - 3, "Cima/baixo: campo   X: editar   START: entrar", RGBA(255, 255, 255, 200));
}

#ifdef HOST_TEST
static void host_test_setup(void) {
    const char *m = getenv("CP_MODE");
    if (!m) return;
    if (!strcmp(m, "game") || !strcmp(m, "creator")) {
        Acc *a = &save.acc[0]; memset(a, 0, sizeof(*a)); strcpy(a->name, "Pingu"); a->used = 1; a->color = 0xec47a0; cur_acc = a;
        strcpy(pname, a->name); player_rgb = a->color;
        if (!strcmp(m, "game")) {
            start_game();
            if (getenv("CP_POS")) { sscanf(getenv("CP_POS"), "%f,%f", &pl.x, &pl.y); }
            if (getenv("CP_ROOM")) { int r = atoi(getenv("CP_ROOM")); enter_room(r, ROOMS[r].w * 0.5f, ROOMS[r].h * 0.7f, 2); }
        } else { creator_open(0); state = S_CREATOR; }
    }
}
#endif
/* ================================================================== principal */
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

    load_fonts();
    load_img(I_RING, &ring_tex, -1); load_img(I_BALL, &ball_tex, -1); load_img(I_SPLAT, &splat_tex, -1);
    load_img(I_HUD, &hud_tex, -1); load_img(I_PANEL, &panel_tex, -1);
    for (int i = 0; i < 21; i++) load_img(I_EMO0 + i, &emo_tex[i], -1);
    load_img(I_WHEEL, &wheel_tex, -1); load_img(I_WMASK, &wmask_tex, -1);
    load_img(I_LBG, &lbg_tex, -1); load_img(I_CBX0, &cbx_tex[0], -1); load_img(I_CBX1, &cbx_tex[1], -1);
    for (int i = 0; i < 3; i++) load_img(I_LBTN0 + i, &lbtn_tex[i], -1);
    load_img(I_LNOTE, &lnote_tex, -1);
    room.idx = ROOM_TOWN;
    save_load();
    start_audio();
    mus_want = ROOMS[ROOM_TOWN].music;

    /* sessão salva ("Remember my password"): entra direto */
    cur_acc = NULL;
    if (save.session[0]) cur_acc = acc_find(save.session);
    if (cur_acc) {
        if (cur_acc->color >= 0) { player_rgb = cur_acc->color; strcpy(pname, cur_acc->name); start_game(); }
        else { creator_open(0); state = S_CREATOR; }
    } else login_open(0);

#ifdef HOST_TEST
    host_test_setup();
#endif
    unsigned long long last = sceKernelGetSystemTimeWide();
    while (1) {
        unsigned long long now = sceKernelGetSystemTimeWide();
        float dt = (now - last) / 1000000.0f; last = now;
        if (dt > 0.05f) dt = 0.05f;
        read_input(dt, state != S_GAME || kb.active || emoji_open || menu_open);

        if (state == S_LOGIN) {
            if (update_login(dt)) {
                strcpy(pname, cur_acc->name);
                if (cur_acc->color >= 0) { player_rgb = cur_acc->color; start_game(); }
                else { creator_open(0); state = S_CREATOR; }
            }
        } else if (state == S_CREATOR) {
            if (update_creator(dt)) {
                player_rgb = (int)cr_color();
                if (cur_acc) { cur_acc->color = player_rgb; save_write(); strcpy(pname, cur_acc->name); }
                start_game();
            }
        } else update_game(dt);

        sceGuStart(GU_DIRECT, list);
        sceGuClearColor(0xFF000000);
        sceGuClear(GU_COLOR_BUFFER_BIT);
        tex_on = 1; sceGuEnable(GU_TEXTURE_2D);
        if (state == S_LOGIN) draw_login();
        else if (state == S_CREATOR) draw_creator();
        else draw_game();
        sceGuFinish();
        sceGuSync(0, 0);
        sceDisplayWaitVblankStart();
        sceGuSwapBuffers();
    }
    return 0;
}
