/*
 * Copyright (c) 2013, 2026 Julien Guezennec (JulienWeb.fr)
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

/*
 * xflatclock: the Flat Clock 3D watch (web page in 2013, Android application
 * in 2026) for X11.
 *
 * The watch is a disc tilted in space.  Every pixel of the window is projected
 * back onto the plane of the dial, and its colour is computed there from signed
 * distances to discs, strokes and hands.  No OpenGL, no font file, no image.
 *
 * All dimensions are those of the original style sheet: a dial of 260 units
 * seen from 700 units away.  The origin is the axis of the hands, y points
 * down, z points to the viewer, angles are in degrees.
 */

#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/XInput2.h>
#include <X11/extensions/Xrender.h>
#include <X11/extensions/shape.h>

#include <ctype.h>
#include <err.h>
#include <errno.h>
#include <math.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define nitems(a)	(sizeof(a) / sizeof((a)[0]))
#define RAD(d)		((d) * (float)M_PI / 180)

#define R_DIAL		130.0f	/* radius of the watch */
#define R_INNER		94.0f	/* radius of the inner dial */
#define R_BOX		146.0f	/* half of the window: watch and shadow */
#define R_DIGITS	112.0f	/* centres of the digits */
#define R_TICKS		90.0f	/* centres of the hour ticks */
#define Y_DATE		52.0f	/* centre of the date */
#define THICKNESS	9.0f	/* of the watch */
#define EYE		700.0f	/* distance from the viewer to the dial */

#define TILT_MAX	20.0f	/* degrees */
#define TILT_DIST	300.0f	/* the pointer floats that high, in pixels */
#define SPRING		9.0f	/* rad/s */
#define DAMPING		0.8f
#define FRAME_MS	33

#define DEFSIZE		164	/* same as xclock(1) */
#define MINSIZE		32
#define MAXSIZE		4096

enum ink	{ TRANSLUCENT, WHITE, BLACK };
enum second	{ MATCHED, RED, NOSECOND };
enum digits	{ ALL, QUARTERS, ROMAN, NODIGITS };

/* The six watches of the Android application. */
struct style {
	const char	*name;
	unsigned int	 dial;
	enum ink	 ink;
	enum second	 second;
	enum digits	 digits;
	int		 date;
	float		 weight;	/* half width of the strokes */
	float		 glass;		/* strength of the reflections */
	float		 shine;
	float		 spot;		/* size of the spot of light */
	float		 streak;
};

static const struct style styles[] = {
	{ "julien",  0xf5ff00, BLACK, RED, ALL, 1, 1.1, .50, .56, 1.4, .62 },
	{ "2013",    0x026873, TRANSLUCENT, MATCHED, ALL, 1, 1.1, 1, 0, 1, 0 },
	{ "mono",    0x0a0a0b, WHITE, MATCHED, QUARTERS, 0, 1.5, .45, 0, 1, .60 },
	{ "station", 0xf4f4f1, BLACK, RED, ALL, 0, 1.6, .50, 0, 1, 0 },
	{ "classic", 0x12233f, WHITE, MATCHED, ROMAN, 1, 1.0, .60, .45, 1.2, 0 },
	{ "minimal", 0x2d3136, WHITE, NOSECOND, NODIGITS, 0, 1, .30, 0, 1, .35 },
};

/*
 * Strokes on a grid 6 units wide and 8 units high, y down: a pair of digits per
 * point, a space between strokes.
 */
static const struct glyph {
	char		 c;
	int		 width;
	const char	*strokes;
} glyphs[] = {
	{ '0', 6, "105061675818070110" },
	{ '1', 2, "022028" },
	{ '2', 6, "005061635414050868" },
	{ '3', 6, "0050616354 145465675808" },
	{ '4', 6, "40050666 5358" },
	{ '5', 6, "6000045465675808" },
	{ '6', 6, "50100107185867655404" },
	{ '7', 6, "00506168" },
	{ '8', 6, "105061635414030110 1405071858676554" },
	{ '9', 6, "64140301105061675818" },
	{ 'A', 6, "080110506168 0565" },
	{ 'B', 6, "005061635404 546567580800" },
	{ 'C', 6, "601001071868" },
	{ 'D', 6, "00506167580800" },
	{ 'E', 6, "601001071868 0454" },
	{ 'F', 6, "60100108 0454" },
	{ 'G', 6, "6010010718686434" },
	{ 'H', 6, "0008 6068 0464" },
	{ 'I', 0, "0008" },
	{ 'J', 6, "606758180706" },
	{ 'L', 6, "00071868" },
	{ 'M', 6, "0800346068" },
	{ 'N', 6, "08006860" },
	{ 'O', 6, "105061675818070110" },
	{ 'P', 6, "08005061645505" },
	{ 'R', 6, "08005061645505 3568" },
	{ 'S', 6, "60100103145465675808" },
	{ 'T', 6, "0060 3038" },
	{ 'U', 6, "000718586760" },
	{ 'V', 6, "003860" },
	{ 'W', 6, "0018345860" },
	{ 'X', 6, "0068 6008" },
	{ 'Y', 6, "003460 3438" },
};
#define GAP	2.5f		/* between two glyphs, in grid units */

struct text {
	int			 n;
	float			 width;
	float			 x[16];
	const struct glyph	*g[16];
};

struct rgb {
	float	r, g, b;
};

struct paint {
	struct rgb	c;
	float		a;
};

/* A plane of the watch: from the plane to the window, and back. */
struct plane {
	float	to[9];
	float	from[9];
};

struct rect {
	int	x0, y0, x1, y1;
};

/* An angle, clockwise from noon. */
struct turn {
	float	s, c;
};

static struct {
	struct paint	dial, side, hand, handshadow, second, major, minor, glow;
	struct paint	date, tick, inner, innerglow;
	int		light;		/* the glass darkens a light dial */
	int		solid;		/* opaque hands, with a hub */
} pal;

static struct {
	Display			*dpy;
	Window			 root, win;
	XRenderPictFormat	*argb;
	Pixmap			 pix;
	Picture			 src, dst;
	GC			 gc;
	XImage			*img;
	int			 xi;		/* opcode of XInput 2 */
	int			 w, h;
	int			 x, y;		/* centre, from the root */
	float			 scale;		/* pixels per unit */
	int			 visible;
} x;

static struct style	 st;
static struct text	 labels[12], date;
static struct tm	 tm;
static int		 epoch;		/* seconds since 1970, not the date */
static struct turn	 hours, minutes, seconds, noon[12];
static float		 tiltx, tilty, velx, vely, aimx, aimy;
static struct plane	 face, slices[8];

static float
clamp(float v, float lo, float hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

/* No overflow to fear here, and hypotf(3) is much slower. */
static float
length(float px, float py)
{
	return sqrtf(px * px + py * py);
}

/* How much of a pixel lies inside a shape whose edge is d units away. */
static float
cover(float d)
{
	return clamp(.5f - d * x.scale, 0, 1);
}

/* Gaussian blur of an edge. */
static float
blur(float d, float sigma)
{
	d /= sigma;
	if (d > 3)
		return 0;
	if (d < -3)
		return 1;
	return .5f * erfcf(d * (float)M_SQRT1_2);
}

/* The same for a stroke of the given width, d away from its nearest edge. */
static float
blurstroke(float d, float width, float sigma)
{
	return blur(d, sigma) - blur(d + width, sigma);
}

static void
over(struct rgb *c, const struct paint *p, float a)
{
	a *= p->a;
	c->r += (p->c.r - c->r) * a;
	c->g += (p->c.g - c->g) * a;
	c->b += (p->c.b - c->b) * a;
}

static void
white(struct rgb *c, float a)
{
	static const struct paint p = { { 1, 1, 1 }, 1 };

	over(c, &p, a);
}

static void
black(struct rgb *c, float a)
{
	static const struct paint p = { { 0, 0, 0 }, 1 };

	over(c, &p, a);
}

/*
 * Text
 */

static void
layout(struct text *t, const char *s)
{
	size_t	i;

	t->n = 0;
	t->width = 0;
	for (; *s != '\0' && t->n < (int)nitems(t->g); s++) {
		if (*s == ' ') {
			t->width += 3;
			continue;
		}
		for (i = 0; i < nitems(glyphs); i++)
			if (glyphs[i].c == *s)
				break;
		if (i == nitems(glyphs))
			continue;
		if (t->n > 0)
			t->width += GAP;
		t->x[t->n] = t->width;
		t->g[t->n++] = &glyphs[i];
		t->width += glyphs[i].width;
	}
}

static float
segment(float px, float py, float ax, float ay, float bx, float by)
{
	float	t, dx = bx - ax, dy = by - ay;

	px -= ax;
	py -= ay;
	t = clamp((px * dx + py * dy) / (dx * dx + dy * dy), 0, 1);
	return length(px - t * dx, py - t * dy);
}

/* Distance from (px, py) to the strokes of a text centred on the origin. */
static float
textdist(const struct text *t, float unit, float px, float py)
{
	const char	*s;
	float		 gx, d, best = 1000;
	int		 i;

	px = px / unit + t->width / 2;
	py = py / unit + 4;
	if (py < -3 || py > 11 || px < -3 || px > t->width + 3)
		return best;
	for (i = 0; i < t->n; i++) {
		gx = px - t->x[i];
		if (gx < -3 || gx > t->g[i]->width + 3)
			continue;
		for (s = t->g[i]->strokes; s[0] && s[1] && s[2] && s[3];) {
			if (s[2] == ' ') {
				s += 3;
				continue;
			}
			d = segment(gx, py, s[0] - '0', s[1] - '0',
			    s[2] - '0', s[3] - '0');
			if (d < best)
				best = d;
			s += 2;
		}
	}
	return best * unit;
}

static void
drawtext(struct rgb *c, const struct text *t, float unit, float weight,
    const struct paint *ink, float px, float py)
{
	float	d;

	/* Never thinner than a pixel. */
	weight = fmaxf(weight, .5f / x.scale);
	d = textdist(t, unit, px, py) - weight;
	if (d > 4)
		return;
	if (pal.glow.a > 0)
		over(c, &pal.glow, blurstroke(d, 2 * weight, 1));
	over(c, ink, cover(d));
}

/*
 * Watch
 */

static struct paint
paint(unsigned int rgb, float a)
{
	struct paint	p;

	p.c.r = (rgb >> 16 & 0xff) / 255.f;
	p.c.g = (rgb >> 8 & 0xff) / 255.f;
	p.c.b = (rgb & 0xff) / 255.f;
	p.a = a;
	return p;
}

static float
linear(float v)
{
	return v <= .04045f ? v / 12.92f : powf((v + .055f) / 1.055f, 2.4f);
}

static void
palette(void)
{
	unsigned int	ink;
	float		lum;
	int		dark;

	pal.dial = paint(st.dial, 1);
	lum = .2126f * linear(pal.dial.c.r) + .7152f * linear(pal.dial.c.g) +
	    .0722f * linear(pal.dial.c.b);
	pal.light = lum > .35f;

	/* White on white or black on black cannot be read. */
	if (st.ink == WHITE && 1.05f / (lum + .05f) < 2)
		st.ink = BLACK;
	else if (st.ink == BLACK && (lum + .05f) / .05f < 2)
		st.ink = WHITE;

	pal.solid = st.ink != TRANSLUCENT;
	dark = st.ink == BLACK || (!pal.solid && pal.light);
	ink = dark ? 0x000000 : 0xffffff;

	pal.side = pal.dial;
	if (pal.light)
		black(&pal.side.c, .28f);
	else if (lum < .04f)
		white(&pal.side.c, .16f);

	if (pal.solid) {
		pal.hand = paint(ink, 1);
		pal.major = paint(ink, 1);
		pal.minor = paint(ink, .82f);
		pal.date = paint(ink, .78f);
		pal.tick = paint(ink, .85f);
		pal.glow = paint(ink, 0);
	} else {
		pal.hand = paint(ink, dark ? .5f : .4f);
		pal.major = paint(ink, .9f);
		pal.minor = paint(ink, dark ? .5f : .33f);
		pal.date = pal.minor;
		pal.tick = paint(ink, .4f);
		pal.glow = paint(ink, .25f);
	}
	pal.handshadow = paint(0x000000, pal.solid ? .45f : .25f);
	pal.second = st.second == RED ? paint(0xe2231a, 1) : pal.hand;
	if (pal.light) {
		pal.inner = paint(0x000000, .04f);
		pal.innerglow = paint(0xffffff, 0);
	} else {
		pal.inner = paint(0xffffff, pal.solid ? .08f : .16f);
		pal.innerglow = paint(0xffffff, pal.solid ? .1f : .2f);
	}
}

static struct turn
turn(float deg)
{
	struct turn	t = { sinf(RAD(deg)), cosf(RAD(deg)) };

	return t;
}

static void
setlabels(void)
{
	static const char *const roman[] = { "XII", "I", "II", "III", "IV",
	    "V", "VI", "VII", "VIII", "IX", "X", "XI" };
	char	buf[4];
	int	i;

	for (i = 0; i < 12; i++) {
		snprintf(buf, sizeof(buf), "%d", i == 0 ? 12 : i);
		if (st.digits == NODIGITS || (st.digits == QUARTERS && i % 3))
			buf[0] = '\0';
		layout(&labels[i], st.digits == ROMAN ? roman[i] : buf);
		noon[i] = turn(i * 30);
	}
}

/* Digits, date and ticks. */
static void
drawmarks(struct rgb *c, float px, float py, float r)
{
	const struct paint	*ink;
	float			 along, across, d;
	int			 i;

	if (r > R_TICKS - 6 && r < R_DIAL) {
		/* Turn the nearest hour up to noon. */
		i = ((int)lrintf(atan2f(px, -py) / RAD(30)) + 12) % 12;
		along = px * noon[i].s - py * noon[i].c;
		across = px * noon[i].c + py * noon[i].s;
		ink = i % 3 ? &pal.minor : &pal.major;
		if (labels[i].n == 0) {
			d = segment(across, along, 0, R_DIGITS -
			    (i % 3 ? 5.75f : 8), 0, R_DIGITS +
			    (i % 3 ? 5.75f : 8)) - (i % 3 ? 1.25f : 2);
			over(c, ink, cover(d));
		} else {
			d = fmaxf(fabsf(across) - 1,
			    fabsf(along - R_TICKS) - 4);
			over(c, &pal.tick, cover(d));
			drawtext(c, &labels[i], st.digits == ROMAN ? 1.8f :
			    2.15f, st.weight, ink, across, R_DIGITS - along);
		}
	}
	if (st.date)
		drawtext(c, &date, 1.4f, st.weight * .7f, &pal.date, px,
		    py - Y_DATE);
}

static void
drawhand(struct rgb *c, float px, float py, const struct turn *t, float tip,
    float width, float hub, const struct paint *ink)
{
	float	d, in;

	d = segment(px * t->c + py * t->s, px * t->s - py * t->c, 0,
	    -16 + width / 2, 0, tip - width / 2) - width / 2;
	if (hub > 0)
		d = fminf(d, length(px, py) - hub);
	if (d > 5)
		return;
	in = cover(d);
	over(c, &pal.handshadow, blurstroke(d, width, 1.5f) * (1 - in));
	over(c, ink, in);
}

static void
drawhands(struct rgb *c, float px, float py)
{
	float	hub = pal.solid ? 6 : 0;
	int	under = !pal.solid && st.second == MATCHED;

	/* In 2013 the translucent second hand ran below the others. */
	if (under) {
		drawhand(c, px, py, &seconds, 94, 2, 0, &pal.second);
		drawhand(c, px, py, &minutes, 78, 4, hub, &pal.hand);
	}
	drawhand(c, px, py, &hours, 66, 8, 0, &pal.hand);
	if (!under) {
		drawhand(c, px, py, &minutes, 78, 4, hub, &pal.hand);
		if (st.second != NOSECOND)
			drawhand(c, px, py, &seconds, 94, 2,
			    st.second == RED ? 3.5f : 0, &pal.second);
	}
}

/* Reflections on the glass: they slide when the watch tilts. */
static void
drawglass(struct rgb *c, float px, float py, float r)
{
	float	t, dx, dy, a;

	if (st.glass > 0) {
		t = length(px - 50 + 5 * tilty, py - 50 + tiltx) / 254.6f;
		t = clamp((t - .08f) / .62f, 0, 1);
		if (pal.light)
			black(c, .24f * st.glass * t);
		else
			white(c, .42f * st.glass * (1 - t));
	}
	if (st.shine > 0) {
		dx = px + .6f * tilty;
		dy = py + .6f * tiltx;
		/* A lens at the top of the glass... */
		t = clamp((dy + 130) / 112, 0, 1);
		white(c, (.45f - .41f * t) * st.shine *
		    cover(length(dx, dy + 166) - 148));
		/* ... and a spot of light. */
		t = length(dx + 40, dy + 74) / (30 * st.spot);
		if (t < 1)
			white(c, .55f * st.shine * (1 - t));
	}
	if (st.streak > 0) {
		t = fabsf((px + 34 + 2.5f * tilty) * cosf(RAD(25)) +
		    py * sinf(RAD(25))) / 84;
		if (t < 1)
			white(c, .5f * st.streak * (1 - t) * cover(r - 127));
	}
	if (st.glass > 0) {
		a = (pal.light ? .1f : .2f) * st.glass;
		dx = a * blur(R_DIAL - r, 2.5f);
		dy = a * blur(R_DIAL - length(px - 5, py - 10), 5);
		a *= blur(R_DIAL - length(px + 5, py + 10), 5);
		if (pal.light) {
			black(c, dx);
			black(c, dy);
			black(c, a);
		} else {
			white(c, dx);
			white(c, dy);
			white(c, a);
		}
	}
}

/* The plane at height z of the tilted watch, seen in perspective. */
static void
setplane(struct plane *p, float z)
{
	float	 sx = sinf(RAD(tiltx)), cx = cosf(RAD(tiltx));
	float	 sy = sinf(RAD(tilty)), cy = cosf(RAD(tilty));
	float	*m = p->to, *n = p->from, det;

	m[0] = cy;
	m[1] = 0;
	m[2] = sy * z;
	m[3] = sx * sy;
	m[4] = cx;
	m[5] = -sx * cy * z;
	m[6] = cx * sy / EYE;
	m[7] = -sx / EYE;
	m[8] = 1 - cx * cy * z / EYE;

	n[0] = m[4] * m[8] - m[5] * m[7];
	n[1] = m[2] * m[7] - m[1] * m[8];
	n[2] = m[1] * m[5] - m[2] * m[4];
	n[3] = m[5] * m[6] - m[3] * m[8];
	n[4] = m[0] * m[8] - m[2] * m[6];
	n[5] = m[2] * m[3] - m[0] * m[5];
	n[6] = m[3] * m[7] - m[4] * m[6];
	n[7] = m[1] * m[6] - m[0] * m[7];
	n[8] = m[0] * m[4] - m[1] * m[3];
	det = m[0] * n[0] + m[1] * n[3] + m[2] * n[6];
	for (z = 1 / det; n < p->from + 9; n++)
		*n *= z;
}

static void
project(const float *m, float *px, float *py)
{
	float	u = *px, v = *py, w = m[6] * u + m[7] * v + m[8];

	*px = (m[0] * u + m[1] * v + m[2]) / w;
	*py = (m[3] * u + m[4] * v + m[5]) / w;
}

/* Colour of the window at (u, v), alpha premultiplied. */
static uint32_t
pixel(float u, float v)
{
	struct rgb	c = { 0, 0, 0 }, d;
	float		px, py, r, a, in, side = 0;
	size_t		i;

	/* The shadow moves away from the side which comes forward. */
	a = .55f * blur(length(u + .2f * tilty, v - 6 - .2f * tiltx) - R_DIAL,
	    3);

	px = u;
	py = v;
	project(face.from, &px, &py);
	r = length(px, py);
	in = cover(r - R_DIAL);

	if (in < 1 && r < R_DIAL + 10 && (tiltx != 0 || tilty != 0)) {
		for (i = 0; i < nitems(slices) && side < 1; i++) {
			px = u;
			py = v;
			project(slices[i].from, &px, &py);
			side = fmaxf(side, cover(length(px, py) - R_DIAL));
		}
		c.r = pal.side.c.r * side;
		c.g = pal.side.c.g * side;
		c.b = pal.side.c.b * side;
		a = side + a * (1 - side);
		px = u;
		py = v;
		project(face.from, &px, &py);
	}

	if (in > 0) {
		d = pal.dial.c;
		black(&d, .5f * blur(R_DIAL - r, 1));
		drawmarks(&d, px, py, r);
		side = cover(r - R_INNER);
		over(&d, &pal.innerglow, (1 - side) * blur(r - R_INNER, 5));
		black(&d, .2f * (1 - side) * blur(r - R_INNER, 1.5f));
		over(&d, &pal.inner, side);
		if (r < R_INNER + 6)
			drawhands(&d, px, py);
		drawglass(&d, px, py, r);
		c.r += (d.r - c.r) * in;
		c.g += (d.g - c.g) * in;
		c.b += (d.b - c.b) * in;
		a += (1 - a) * in;
	}
	return (uint32_t)lrintf(a * 255) << 24 |
	    (uint32_t)lrintf(clamp(c.r, 0, a) * 255) << 16 |
	    (uint32_t)lrintf(clamp(c.g, 0, a) * 255) << 8 |
	    (uint32_t)lrintf(clamp(c.b, 0, a) * 255);
}

/*
 * Window
 */

static void
resize(int w, int h)
{
	Pixmap				 mask;
	char				*bits;
	uint32_t			*data;
	int				 i, j, stride;
	float				 r;

	if (x.img != NULL) {
		XDestroyImage(x.img);
		XRenderFreePicture(x.dpy, x.src);
		XFreeGC(x.dpy, x.gc);
		XFreePixmap(x.dpy, x.pix);
	}
	x.w = w = w < 1 ? 1 : w > MAXSIZE ? MAXSIZE : w;
	x.h = h = h < 1 ? 1 : h > MAXSIZE ? MAXSIZE : h;
	x.scale = (w < h ? w : h) / (2 * R_BOX);

	if ((data = calloc((size_t)w * h, sizeof(*data))) == NULL)
		err(1, NULL);
	x.img = XCreateImage(x.dpy, NULL, 32, ZPixmap, 0, (char *)data, w, h,
	    32, 0);
	if (x.img == NULL)
		errx(1, "cannot create an image");
	x.img->byte_order = *(const char *)&(const int){ 1 } ? LSBFirst :
	    MSBFirst;
	XInitImage(x.img);

	x.pix = XCreatePixmap(x.dpy, x.win, w, h, 32);
	x.gc = XCreateGC(x.dpy, x.pix, 0, NULL);
	x.src = XRenderCreatePicture(x.dpy, x.pix, x.argb, 0, NULL);

	/*
	 * The window is a disc, shadow included.  It shows the background of
	 * the root window around the watch, so that edges and shadow are
	 * smooth without a compositing manager.
	 */
	stride = (w + 7) / 8;
	if ((bits = calloc(stride, h)) == NULL)
		err(1, NULL);
	for (j = 0; j < h; j++)
		for (i = 0; i < w; i++) {
			r = length(i + .5f - w / 2.f, j + .5f - h / 2.f);
			if (r < R_BOX * x.scale)
				bits[j * stride + i / 8] |= 1 << i % 8;
		}
	mask = XCreateBitmapFromData(x.dpy, x.win, bits, w, h);
	XShapeCombineMask(x.dpy, x.win, ShapeBounding, 0, 0, mask, ShapeSet);
	XFreePixmap(x.dpy, mask);
	free(bits);
}

/* Around the second hand, in pixels. */
static struct rect
handrect(int sec)
{
	struct rect	rc;
	float		s = sinf(RAD(sec * 6)), k = cosf(RAD(sec * 6));
	float		ax = 94 * s, ay = -94 * k, bx = -16 * s, by = 16 * k;

	project(face.to, &ax, &ay);
	project(face.to, &bx, &by);
	rc.x0 = (int)floorf((fminf(ax, bx) - 6) * x.scale + x.w / 2.f);
	rc.y0 = (int)floorf((fminf(ay, by) - 6) * x.scale + x.h / 2.f);
	rc.x1 = (int)ceilf((fmaxf(ax, bx) + 6) * x.scale + x.w / 2.f);
	rc.y1 = (int)ceilf((fmaxf(ay, by) + 6) * x.scale + x.h / 2.f);
	return rc;
}

/* Around the ten digits of the Unix time, inside the window at any tilt. */
static struct rect
daterect(void)
{
	struct rect	rc;
	float		ax = -64, ay = Y_DATE - 9, bx = 64, by = Y_DATE + 9;

	project(face.to, &ax, &ay);
	project(face.to, &bx, &by);
	rc.x0 = (int)floorf((ax - 4) * x.scale + x.w / 2.f);
	rc.y0 = (int)floorf((fminf(ay, by) - 4) * x.scale + x.h / 2.f);
	rc.x1 = (int)ceilf((bx + 4) * x.scale + x.w / 2.f);
	rc.y1 = (int)ceilf((fmaxf(ay, by) + 4) * x.scale + x.h / 2.f);
	return rc;
}

static void
redraw(const struct rect *rc)
{
	uint32_t	*line;
	float		 u, v;
	int		 i, j;

	for (j = rc->y0; j < rc->y1; j++) {
		line = (uint32_t *)(void *)(x.img->data +
		    (size_t)j * x.img->bytes_per_line);
		v = (j + .5f - x.h / 2.f) / x.scale;
		for (i = rc->x0; i < rc->x1; i++) {
			u = (i + .5f - x.w / 2.f) / x.scale;
			line[i] = length(u, v) < R_BOX ? pixel(u, v) : 0;
		}
	}
	XPutImage(x.dpy, x.pix, x.gc, x.img, rc->x0, rc->y0, rc->x0, rc->y0,
	    rc->x1 - rc->x0, rc->y1 - rc->y0);
	XRenderComposite(x.dpy, PictOpOver, x.src, None, x.dst, rc->x0, rc->y0,
	    0, 0, rc->x0, rc->y0, rc->x1 - rc->x0, rc->y1 - rc->y0);
}

static void
redrawall(void)
{
	struct rect	rc = { 0, 0, x.w, x.h };
	size_t		i;

	setplane(&face, 0);
	for (i = 0; i < nitems(slices); i++)
		setplane(&slices[i], -THICKNESS * (i + 1) / nitems(slices));
	XClearWindow(x.dpy, x.win);
	redraw(&rc);
}

/* One second later: only the second hand has moved, on an opaque dial. */
static void
redrawhand(int from, int to)
{
	struct rect	a = handrect(from), b = handrect(to);

	a.x0 = a.x0 < b.x0 ? a.x0 : b.x0;
	a.y0 = a.y0 < b.y0 ? a.y0 : b.y0;
	a.x1 = a.x1 > b.x1 ? a.x1 : b.x1;
	a.y1 = a.y1 > b.y1 ? a.y1 : b.y1;
	a.x0 = a.x0 < 0 ? 0 : a.x0;
	a.y0 = a.y0 < 0 ? 0 : a.y0;
	a.x1 = a.x1 > x.w ? x.w : a.x1;
	a.y1 = a.y1 > x.h ? x.h : a.y1;
	if (a.x0 < a.x1 && a.y0 < a.y1)
		redraw(&a);
	if (epoch) {
		a = daterect();
		redraw(&a);
	}
}

/* The watch faces the pointer. */
static void
aim(void)
{
	Window		w;
	unsigned int	mask;
	int		px, py, i;
	float		dx, dy, d;

	if (!XQueryPointer(x.dpy, x.root, &w, &w, &px, &py, &i, &i, &mask))
		return;
	dx = px - x.x;
	dy = py - x.y;
	d = sqrtf(dx * dx + dy * dy + TILT_DIST * TILT_DIST);
	aimx = -TILT_MAX * dy / d;
	aimy = TILT_MAX * dx / d;
}

/* A damped spring; returns 0 once the watch is at rest. */
static int
swing(float dt)
{
	int	i, n = (int)ceilf(dt * 240);

	for (i = 0; i < n; i++) {
		velx += (SPRING * SPRING * (aimx - tiltx) -
		    2 * DAMPING * SPRING * velx) * dt / n;
		vely += (SPRING * SPRING * (aimy - tilty) -
		    2 * DAMPING * SPRING * vely) * dt / n;
		tiltx += velx * dt / n;
		tilty += vely * dt / n;
	}
	if (fabsf(aimx - tiltx) > .05f || fabsf(aimy - tilty) > .05f ||
	    fabsf(velx) > .3f || fabsf(vely) > .3f)
		return 1;
	tiltx = aimx;
	tilty = aimy;
	velx = vely = 0;
	return 0;
}

static void
settime(time_t now)
{
	char	buf[32], day[8], month[8], *p;
	int	i;

	tm = *localtime(&now);
	hours = turn(tm.tm_hour * 30 + tm.tm_min / 2.f);
	minutes = turn(tm.tm_min * 6);
	seconds = turn(tm.tm_sec * 6);
	if (!st.date)
		return;
	if (epoch) {
		snprintf(buf, sizeof(buf), "%lld", (long long)now);
		layout(&date, buf);
		/* Same width for all digits, or the number would shake. */
		for (i = 0; i < date.n; i++)
			date.x[i] = i * (6 + GAP) + (6 - date.g[i]->width) / 2.f;
		date.width = date.n * (6 + GAP) - GAP;
		return;
	}
	strftime(day, sizeof(day), "%a", &tm);
	strftime(month, sizeof(month), "%b", &tm);
	snprintf(buf, sizeof(buf), "%s %d %s", day, tm.tm_mday, month);
	for (p = buf; *p != '\0'; p++)
		*p = toupper((unsigned char)*p);
	layout(&date, buf);
}

static int64_t
msec(clockid_t clock)
{
	struct timespec	ts;

	if (clock_gettime(clock, &ts) == -1)
		err(1, "clock_gettime");
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static __dead void
usage(void)
{
	size_t	i;

	fprintf(stderr, "usage: xflatclock [-still] [-unix] [-dial color] "
	    "[-display display]\n\t[-geometry geometry] [-style ");
	for (i = 0; i < nitems(styles); i++)
		fprintf(stderr, "%s%s", i ? " | " : "", styles[i].name);
	fprintf(stderr, "]\n");
	exit(1);
}

int
main(int argc, char *argv[])
{
	const char		*display = NULL, *geometry = NULL, *dial = NULL;
	XSetWindowAttributes	 wa;
	XSizeHints		 sh = { 0 };
	XWMHints		 wh = { 0 };
	XClassHint		 ch;
	XVisualInfo		*vi, vt;
	XIEventMask		 em;
	XColor			 color;
	XEvent			 ev;
	Window			 child;
	Atom			 delwin;
	struct pollfd		 pfd;
	unsigned char		 emask[XIMaskLen(XI_LASTEVENT)] = { 0 };
	unsigned int		 uw = DEFSIZE, uh = DEFSIZE;
	int64_t			 now, mono, last = 0, next = 0, timeout, shown = 0;
	int			 i, n, scr, flags = 0, px = 0, py = 0, still = 0;
	int			 all = 0, moved = 1, moving = 0, sec;
	int			 major = 2, minor = 0;
	size_t			 k = 0;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-still") == 0) {
			still = 1;
			continue;
		}
		if (strcmp(argv[i], "-unix") == 0) {
			epoch = 1;
			continue;
		}
		if (i + 1 == argc)
			usage();
		if (strcmp(argv[i], "-dial") == 0)
			dial = argv[++i];
		else if (strcmp(argv[i], "-display") == 0)
			display = argv[++i];
		else if (strcmp(argv[i], "-geometry") == 0)
			geometry = argv[++i];
		else if (strcmp(argv[i], "-style") == 0) {
			i++;
			for (k = 0; k < nitems(styles); k++)
				if (strcmp(argv[i], styles[k].name) == 0)
					break;
			if (k == nitems(styles))
				usage();
		} else
			usage();
	}
	st = styles[k];
	st.date |= epoch;

	if ((x.dpy = XOpenDisplay(display)) == NULL)
		errx(1, "cannot open display %s", XDisplayName(display));
	scr = DefaultScreen(x.dpy);
	x.root = RootWindow(x.dpy, scr);

	if (dial != NULL) {
		if (!XParseColor(x.dpy, DefaultColormap(x.dpy, scr), dial,
		    &color))
			errx(1, "unknown color %s", dial);
		st.dial = (color.red >> 8) << 16 | (color.green >> 8) << 8 |
		    color.blue >> 8;
	}
	palette();
	setlabels();

	if (!XRenderQueryExtension(x.dpy, &i, &n) ||
	    !XShapeQueryExtension(x.dpy, &i, &n))
		errx(1, "the X server lacks the RENDER or SHAPE extension");
	x.argb = XRenderFindStandardFormat(x.dpy, PictStandardARGB32);

	if (geometry != NULL)
		flags = XParseGeometry(geometry, &px, &py, &uw, &uh);
	if (uw < MINSIZE || uh < MINSIZE || uw > MAXSIZE || uh > MAXSIZE)
		errx(1, "bad geometry %s", geometry);
	if (flags & XNegative)
		px += DisplayWidth(x.dpy, scr) - (int)uw;
	if (flags & YNegative)
		py += DisplayHeight(x.dpy, scr) - (int)uh;

	wa.background_pixmap = ParentRelative;
	wa.event_mask = ExposureMask | StructureNotifyMask |
	    VisibilityChangeMask;
	x.win = XCreateWindow(x.dpy, x.root, px, py, uw, uh, 0, CopyFromParent,
	    InputOutput, CopyFromParent, CWBackPixmap | CWEventMask, &wa);

	sh.flags = PMinSize | PAspect | PWinGravity;
	sh.flags |= flags & (XValue | YValue) ? USPosition : 0;
	sh.flags |= flags & (WidthValue | HeightValue) ? USSize : PSize;
	sh.x = px;
	sh.y = py;
	sh.width = uw;
	sh.height = uh;
	sh.min_width = sh.min_height = MINSIZE;
	sh.min_aspect.x = sh.min_aspect.y = 1;
	sh.max_aspect.x = sh.max_aspect.y = 1;
	sh.win_gravity = flags & XNegative ?
	    (flags & YNegative ? SouthEastGravity : NorthEastGravity) :
	    (flags & YNegative ? SouthWestGravity : NorthWestGravity);
	wh.flags = InputHint | StateHint;
	wh.input = False;
	wh.initial_state = NormalState;
	ch.res_name = "xflatclock";
	ch.res_class = "XFlatClock";
	XmbSetWMProperties(x.dpy, x.win, "xflatclock", "xflatclock", argv,
	    argc, &sh, &wh, &ch);
	delwin = XInternAtom(x.dpy, "WM_DELETE_WINDOW", False);
	XSetWMProtocols(x.dpy, x.win, &delwin, 1);

	/* Pointer motion everywhere, without polling. */
	if (!still && XQueryExtension(x.dpy, "XInputExtension", &x.xi, &i,
	    &n) && XIQueryVersion(x.dpy, &major, &minor) == Success) {
		XISetMask(emask, XI_RawMotion);
		em.deviceid = XIAllMasterDevices;
		em.mask_len = sizeof(emask);
		em.mask = emask;
		XISelectEvents(x.dpy, x.root, &em, 1);
	} else
		still = 1;

	vt.visualid = XVisualIDFromVisual(DefaultVisual(x.dpy, scr));
	vi = XGetVisualInfo(x.dpy, VisualIDMask, &vt, &n);
	if (vi == NULL || x.argb == NULL)
		errx(1, "no usable visual");
	x.dst = XRenderCreatePicture(x.dpy, x.win,
	    XRenderFindVisualFormat(x.dpy, vi->visual), 0, NULL);
	XFree(vi);
	resize(uw, uh);
	XMapWindow(x.dpy, x.win);

	tzset();
	settime(time(NULL));
#ifdef __OpenBSD__
	if (pledge("stdio", NULL) == -1)
		err(1, "pledge");
#endif

	pfd.fd = ConnectionNumber(x.dpy);
	pfd.events = POLLIN;
	for (;;) {
		while (XPending(x.dpy)) {
			XNextEvent(x.dpy, &ev);
			switch (ev.type) {
			case ConfigureNotify:
				if (ev.xconfigure.width != x.w ||
				    ev.xconfigure.height != x.h)
					resize(ev.xconfigure.width,
					    ev.xconfigure.height);
				XTranslateCoordinates(x.dpy, x.win, x.root,
				    x.w / 2, x.h / 2, &x.x, &x.y, &child);
				all = moved = 1;
				break;
			case Expose:
				all = 1;
				break;
			case VisibilityNotify:
				x.visible = ev.xvisibility.state !=
				    VisibilityFullyObscured;
				break;
			case UnmapNotify:
				x.visible = 0;
				break;
			case ClientMessage:
				if ((Atom)ev.xclient.data.l[0] == delwin) {
					XCloseDisplay(x.dpy);
					return 0;
				}
				break;
			case GenericEvent:
				if (ev.xcookie.extension == x.xi)
					moved = 1;
				break;
			}
		}

		now = msec(CLOCK_REALTIME);
		mono = msec(CLOCK_MONOTONIC);
		timeout = -1;
		if (x.visible) {
			if (!still && (moved || moving) && mono >= next) {
				if (moved)
					aim();
				moving = swing(moving ?
				    clamp((mono - last) / 1000.f, 0, .25f) :
				    FRAME_MS / 1000.f);
				moved = 0;
				all = 1;
				last = mono;
			}
			sec = tm.tm_sec;
			if (now / 1000 != shown) {
				settime(now / 1000);
				/* A new minute, or the clock was changed. */
				if (now / 1000 != shown + 1 || tm.tm_sec == 0)
					all = 1;
			}
			if (all)
				redrawall();
			else if (now / 1000 != shown &&
			    (epoch || st.second != NOSECOND))
				redrawhand(sec, tm.tm_sec);
			shown = now / 1000;
			if (all) {
				/* Leave most of the processor to others. */
				n = 3 * (int)(msec(CLOCK_MONOTONIC) - mono);
				next = mono + (n > FRAME_MS ? n : FRAME_MS);
			}
			all = 0;

			timeout = 1000 - now % 1000;
			if (st.second == NOSECOND && !epoch)
				timeout += (59 - tm.tm_sec) * 1000;
			if (!still && (moved || moving)) {
				mono = msec(CLOCK_MONOTONIC);
				if (next - mono < timeout)
					timeout = next > mono ? next - mono : 0;
			}
		}
		if (XPending(x.dpy))
			continue;
		if (poll(&pfd, 1, (int)timeout) == -1 && errno != EINTR)
			err(1, "poll");
	}
}
