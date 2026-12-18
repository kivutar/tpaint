#include <u.h>
#include <libc.h>
#include <draw.h>
#include <event.h>
#include <keyboard.h>

enum {
	Ncol = 16,
	Nundo = 64,
	Cell = 20,
	Pad = 4,
};

enum {
	Pen,
	Fill,
	Box,
	Frame,
};

typedef struct Mach Mach;
typedef struct Undo Undo;

/* the colours of a console: levels per channel and the palette file format */
struct Mach {
	char	*name;
	int	bits;
	int	size;
	void	(*get)(uchar*, uchar*);
	void	(*put)(uchar*, uchar*);
};

struct Undo {
	uchar	*pix;
	int	wid, ht;
	uchar	pal[Ncol][3];
};

static void
smsget(uchar *e, uchar *l)
{
	l[0] = e[0] & 3;
	l[1] = e[0]>>2 & 3;
	l[2] = e[0]>>4 & 3;
}

static void
smsput(uchar *e, uchar *l)
{
	e[0] = l[0] | l[1]<<2 | l[2]<<4;
}

static void
mdget(uchar *e, uchar *l)
{
	l[0] = e[1]>>1 & 7;
	l[1] = e[1]>>5;
	l[2] = e[0]>>1 & 7;
}

static void
mdput(uchar *e, uchar *l)
{
	e[0] = l[2]<<1;
	e[1] = l[0]<<1 | l[1]<<5;
}

Mach machs[] = {
	"sms",	2, 1, smsget, smsput,
	"md",	3, 2, mdget, mdput,
};

Mach *mach;
int max;
char *file, *palfile;
int wid, ht;
uchar *pix;
uchar pal[Ncol][3];
int npal;
int cur;
int tool;
char *tools[] = {"pen", "fill", "box", "frame"};
char toolkeys[] = "pfbr";
Image *ink[Ncol], *back, *gridc;
int zoom, grid = 1;
Point org;
Rectangle canvasr, panelr;
Undo undo[Nundo];
int nundo;
int dirty;
char msg[ERRMAX];

void*
emalloc(ulong n)
{
	void *p;

	if((p = mallocz(n, 1)) == nil)
		sysfatal("malloc: %r");
	return p;
}

int
level(int c)
{
	return (c*max + 127) / 255;
}

int
lv(int l)
{
	return l*255 / max;
}

ulong
rgba(uchar *l)
{
	return lv(l[0])<<24 | lv(l[1])<<16 | lv(l[2])<<8 | 0xff;
}

Image*
colour(uchar *l)
{
	Image *i;

	if((i = allocimage(display, Rect(0,0,1,1), RGB24, 1, rgba(l))) == nil)
		sysfatal("allocimage: %r");
	return i;
}

void
setink(int i)
{
	freeimage(ink[i]);
	ink[i] = colour(pal[i]);
}

int
slot(uchar *l)
{
	int i;

	for(i = 0; i < npal; i++)
		if(memcmp(pal[i], l, 3) == 0)
			return i;
	if(npal == Ncol)
		return -1;
	memmove(pal[npal], l, 3);
	return npal++;
}

void
readpal(void)
{
	uchar e[Ncol*2];
	int fd, n;

	if((fd = open(palfile, OREAD)) < 0)
		return;
	n = readn(fd, e, Ncol*mach->size);
	close(fd);
	for(npal = 0; npal < n/mach->size; npal++)
		mach->get(e + npal*mach->size, pal[npal]);
}

void
readpix(int fd)
{
	Image *i, *t;
	uchar *buf, *b, l[3];
	int n, k, c;

	if((i = readimage(display, fd, 0)) == nil)
		sysfatal("%s: %r", file);
	wid = Dx(i->r);
	ht = Dy(i->r);
	if((t = allocimage(display, i->r, RGB24, 0, DBlack)) == nil)
		sysfatal("allocimage: %r");
	draw(t, t->r, i, nil, i->r.min);
	n = wid*ht*3;
	buf = emalloc(n);
	if(unloadimage(t, t->r, buf, n) != n)
		sysfatal("unloadimage: %r");
	pix = emalloc(wid*ht);
	for(k = 0, b = buf; k < wid*ht; k++, b += 3){
		l[0] = level(b[2]);
		l[1] = level(b[1]);
		l[2] = level(b[0]);
		if((c = slot(l)) < 0)
			sysfatal("%s: more than %d colours", file, Ncol);
		pix[k] = c;
	}
	free(buf);
	freeimage(t);
	freeimage(i);
}

void
status(char *fmt, ...)
{
	va_list arg;

	va_start(arg, fmt);
	vsnprint(msg, sizeof msg, fmt, arg);
	va_end(arg);
}

void
save(void)
{
	Image *t;
	uchar *buf, *b, *l, e[Ncol*2];
	int fd, n, k;

	n = wid*ht*3;
	buf = emalloc(n);
	for(k = 0, b = buf; k < wid*ht; k++){
		l = pal[pix[k]];
		*b++ = lv(l[2]);
		*b++ = lv(l[1]);
		*b++ = lv(l[0]);
	}
	if((t = allocimage(display, Rect(0,0,wid,ht), RGB24, 0, DNofill)) == nil)
		sysfatal("allocimage: %r");
	loadimage(t, t->r, buf, n);
	free(buf);
	fd = create(file, OWRITE, 0666);
	if(fd < 0 || writeimage(fd, t, 0) < 0){
		status("%s: %r", file);
		close(fd);
		freeimage(t);
		return;
	}
	close(fd);
	freeimage(t);
	if(palfile != nil){
		for(k = 0; k < Ncol; k++)
			mach->put(e + k*mach->size, pal[k]);
		fd = create(palfile, OWRITE, 0666);
		if(fd < 0 || write(fd, e, Ncol*mach->size) != Ncol*mach->size){
			status("%s: %r", palfile);
			close(fd);
			return;
		}
		close(fd);
	}
	dirty = 0;
	status("wrote %s", file);
}

void
pushundo(void)
{
	Undo *u;

	if(nundo == Nundo){
		free(undo[0].pix);
		memmove(undo, undo+1, (Nundo-1)*sizeof undo[0]);
		nundo--;
	}
	u = &undo[nundo++];
	u->pix = emalloc(wid*ht);
	memmove(u->pix, pix, wid*ht);
	u->wid = wid;
	u->ht = ht;
	memmove(u->pal, pal, sizeof pal);
}

int
popundo(void)
{
	Undo *u;
	int i;

	if(nundo == 0)
		return 0;
	u = &undo[--nundo];
	free(pix);
	pix = u->pix;
	wid = u->wid;
	ht = u->ht;
	memmove(pal, u->pal, sizeof pal);
	for(i = 0; i < Ncol; i++)
		setink(i);
	dirty = 1;
	return 1;
}

Rectangle
cellr(Point p)
{
	p = addpt(canvasr.min, mulpt(subpt(p, org), zoom));
	return Rpt(p, addpt(p, Pt(zoom, zoom)));
}

Point
s2c(Point p)
{
	return addpt(org, divpt(subpt(p, canvasr.min), zoom));
}

Rectangle
slotr(int i)
{
	Point p;

	p = addpt(panelr.min, Pt(Pad + Cell + i*Cell, Pad));
	return Rpt(p, addpt(p, Pt(Cell, Cell)));
}

Rectangle
levelr(int c, int l)
{
	return rectaddpt(slotr(l), Pt(0, (c+1)*Cell));
}

void
mark(Rectangle r)
{
	border(screen, r, 2, display->black, ZP);
	border(screen, insetrect(r, 2), 1, display->white, ZP);
}

void
drawgrid(Rectangle r)
{
	int x, y, s;

	for(x = org.x+7 & ~7; x < org.x + Dx(r)/zoom; x += 8){
		s = r.min.x + (x-org.x)*zoom;
		draw(screen, Rect(s, r.min.y, s+1, r.max.y), gridc, nil, ZP);
	}
	for(y = org.y+7 & ~7; y < org.y + Dy(r)/zoom; y += 8){
		s = r.min.y + (y-org.y)*zoom;
		draw(screen, Rect(r.min.x, s, r.max.x, s+1), gridc, nil, ZP);
	}
}

void
drawcanvas(void)
{
	Rectangle r;
	Image *t;
	uchar *buf, *b, *l;
	int x, y, w, h, n;

	draw(screen, canvasr, back, nil, ZP);
	w = Dx(canvasr)/zoom;
	if(w > wid - org.x)
		w = wid - org.x;
	h = Dy(canvasr)/zoom;
	if(h > ht - org.y)
		h = ht - org.y;
	if(w <= 0 || h <= 0)
		return;
	r = Rpt(canvasr.min, addpt(canvasr.min, Pt(w*zoom, h*zoom)));
	if((t = allocimage(display, r, RGB24, 0, DNofill)) == nil)
		sysfatal("allocimage: %r");
	n = Dx(r)*Dy(r)*3;
	buf = emalloc(n);
	b = buf;
	for(y = 0; y < Dy(r); y++)
		for(x = 0; x < Dx(r); x++){
			l = pal[pix[(org.y + y/zoom)*wid + org.x + x/zoom]];
			*b++ = lv(l[2]);
			*b++ = lv(l[1]);
			*b++ = lv(l[0]);
		}
	loadimage(t, r, buf, n);
	draw(screen, r, t, nil, r.min);
	free(buf);
	freeimage(t);
	if(grid && zoom >= 4)
		drawgrid(r);
}

void
drawpanel(void)
{
	Image *c;
	uchar l[3];
	char s[2];
	int i, j;

	draw(screen, panelr, display->white, nil, ZP);
	for(i = 0; i < Ncol; i++)
		draw(screen, slotr(i), ink[i], nil, ZP);
	mark(slotr(cur));
	s[1] = 0;
	for(i = 0; i < 3; i++){
		s[0] = "rgb"[i];
		string(screen, Pt(panelr.min.x + Pad, levelr(i, 0).min.y), display->black, ZP, font, s);
		memmove(l, pal[cur], 3);
		for(j = 0; j <= max; j++){
			l[i] = j;
			c = colour(l);
			draw(screen, levelr(i, j), c, nil, ZP);
			freeimage(c);
		}
		mark(levelr(i, pal[cur][i]));
	}
	string(screen, addpt(slotr(Ncol).min, Pt(Pad, 0)), display->black, ZP, font, msg);
}

void
redraw(void)
{
	drawcanvas();
	drawpanel();
}

void
clamporg(void)
{
	int w, h;

	w = Dx(canvasr)/zoom;
	h = Dy(canvasr)/zoom;
	if(org.x > wid - w)
		org.x = wid - w;
	if(org.y > ht - h)
		org.y = ht - h;
	if(org.x < 0)
		org.x = 0;
	if(org.y < 0)
		org.y = 0;
}

void
setzoom(int z)
{
	if(z < 1)
		z = 1;
	if(z > 64)
		z = 64;
	zoom = z;
	clamporg();
	redraw();
}

void
layout(void)
{
	panelr = screen->r;
	panelr.min.y = panelr.max.y - 4*Cell - 2*Pad;
	canvasr = screen->r;
	canvasr.max.y = panelr.min.y;
}

void
eresized(int new)
{
	if(new && getwindow(display, Refnone) < 0)
		sysfatal("getwindow: %r");
	layout();
	clamporg();
	redraw();
	flushimage(display, 1);
}

void
setpix(Point p)
{
	Rectangle r;

	if(p.x < 0 || p.y < 0 || p.x >= wid || p.y >= ht)
		return;
	pix[p.y*wid + p.x] = cur;
	dirty = 1;
	r = cellr(p);
	if(!rectinrect(r, canvasr))
		return;
	if(grid && zoom >= 4){
		if(p.x%8 == 0)
			r.min.x++;
		if(p.y%8 == 0)
			r.min.y++;
	}
	draw(screen, r, ink[cur], nil, ZP);
}

void
paint(Point a, Point b)
{
	int dx, dy, sx, sy, e, e2;

	dx = abs(b.x - a.x);
	dy = -abs(b.y - a.y);
	sx = a.x < b.x ? 1 : -1;
	sy = a.y < b.y ? 1 : -1;
	e = dx + dy;
	for(;;){
		setpix(a);
		if(eqpt(a, b))
			break;
		e2 = 2*e;
		if(e2 >= dy){
			e += dy;
			a.x += sx;
		}
		if(e2 <= dx){
			e += dx;
			a.y += sy;
		}
	}
}

void
fill(Point p)
{
	Point *s;
	int n, o;

	if(p.x < 0 || p.y < 0 || p.x >= wid || p.y >= ht)
		return;
	o = pix[p.y*wid + p.x];
	if(o == cur)
		return;
	s = emalloc((4*wid*ht + 1) * sizeof s[0]);
	n = 0;
	s[n++] = p;
	while(n > 0){
		p = s[--n];
		if(p.x < 0 || p.y < 0 || p.x >= wid || p.y >= ht || pix[p.y*wid + p.x] != o)
			continue;
		pix[p.y*wid + p.x] = cur;
		s[n++] = Pt(p.x+1, p.y);
		s[n++] = Pt(p.x-1, p.y);
		s[n++] = Pt(p.x, p.y+1);
		s[n++] = Pt(p.x, p.y-1);
	}
	free(s);
	dirty = 1;
	drawcanvas();
}

/* draws on the image as it was when the button went down */
void
rect(Point a, Point b, int full)
{
	Rectangle r;
	int x, y;

	memmove(pix, undo[nundo-1].pix, wid*ht);
	r = canonrect(Rpt(a, b));
	for(y = r.min.y; y <= r.max.y; y++)
		for(x = r.min.x; x <= r.max.x; x++)
			if(x >= 0 && y >= 0 && x < wid && y < ht
			&& (full || x == r.min.x || x == r.max.x || y == r.min.y || y == r.max.y))
				pix[y*wid + x] = cur;
	dirty = 1;
	drawcanvas();
}

void
pick(Point p)
{
	if(p.x < 0 || p.y < 0 || p.x >= wid || p.y >= ht)
		return;
	cur = pix[p.y*wid + p.x];
	drawpanel();
}

void
panel(Point p)
{
	int i, j;

	for(i = 0; i < Ncol; i++)
		if(ptinrect(p, slotr(i))){
			cur = i;
			drawpanel();
			return;
		}
	for(i = 0; i < 3; i++)
		for(j = 0; j <= max; j++)
			if(ptinrect(p, levelr(i, j)) && pal[cur][i] != j){
				pushundo();
				pal[cur][i] = j;
				setink(cur);
				dirty = 1;
				redraw();
				return;
			}
}

void
key(Rune k)
{
	static int warned;

	switch(k){
	case 'w':
		save();
		drawpanel();
		break;
	case 'u':
		if(popundo()){
			clamporg();
			redraw();
		}
		break;
	case 'g':
		grid = !grid;
		redraw();
		break;
	case 'p':
	case 'f':
	case 'b':
	case 'r':
		tool = strchr(toolkeys, k) - toolkeys;
		status("%s", tools[tool]);
		drawpanel();
		break;
	case '+':
	case '=':
		setzoom(zoom+1);
		break;
	case '-':
		setzoom(zoom-1);
		break;
	case Kleft:
		org.x -= 8;
		setzoom(zoom);
		break;
	case Kright:
		org.x += 8;
		setzoom(zoom);
		break;
	case Kup:
		org.y -= 8;
		setzoom(zoom);
		break;
	case Kdown:
		org.y += 8;
		setzoom(zoom);
		break;
	case 'q':
	case Kdel:
		if(dirty && !warned){
			warned = 1;
			status("unsaved changes");
			drawpanel();
			break;
		}
		exits(nil);
	}
}

/* new pixels take the colour of slot 0 */
void
resize(int w, int h)
{
	uchar *p;
	int x, y;

	pushundo();
	p = emalloc(w*h);
	for(y = 0; y < h && y < ht; y++)
		for(x = 0; x < w && x < wid; x++)
			p[y*w + x] = pix[y*wid + x];
	free(pix);
	pix = p;
	wid = w;
	ht = h;
	dirty = 1;
	clamporg();
	redraw();
}

void
menusize(Mouse *m)
{
	char buf[256], *e;
	int w, h;

	snprint(buf, sizeof buf, "%dx%d", wid, ht);
	if(eenter("size", buf, sizeof buf, m) <= 0)
		return;
	w = strtol(buf, &e, 10);
	if(*e++ != 'x' || w <= 0 || (h = strtol(e, nil, 10)) <= 0){
		status("bad size");
		drawpanel();
	}else
		resize(w, h);
}

char *items[] = {"pen", "fill", "box", "frame", "write", "undo", "size", "zoom in", "zoom out", "grid", "exit", nil};
Menu menu = {items};

void
mouse(Mouse *m)
{
	static int obut;
	static Point last, start;
	Point p;
	int i;

	if(m->buttons & 4){
		if((i = emenuhit(3, m, &menu)) == 6)
			menusize(m);
		else if(i >= 0)
			key("pfbrwu +-gq"[i]);
		obut = 0;
		return;
	}
	p = s2c(m->xy);
	if(m->buttons & 1){
		if(ptinrect(m->xy, canvasr)){
			if((obut & 1) == 0){
				pushundo();
				start = last = p;
				if(tool == Fill)
					fill(p);
			}
			if(tool == Pen)
				paint(last, p);
			else if(tool == Box || tool == Frame)
				rect(start, p, tool == Box);
			last = p;
		}else if((obut & 1) == 0)
			panel(m->xy);
	}else if(m->buttons & 2 && ptinrect(m->xy, canvasr))
		pick(p);
	obut = m->buttons;
}

void
usage(void)
{
	fprint(2, "usage: %s [-m sms|md] [-p palette] [-s wxh] file\n", argv0);
	exits("usage");
}

void
main(int argc, char *argv[])
{
	char *m, *s;
	Event e;
	int fd, i;

	m = "sms";
	s = "16x16";
	ARGBEGIN{
	case 'm':
		m = EARGF(usage());
		break;
	case 'p':
		palfile = EARGF(usage());
		break;
	case 's':
		s = EARGF(usage());
		break;
	default:
		usage();
	}ARGEND
	if(argc != 1)
		usage();
	file = argv[0];
	for(mach = machs; mach < machs + nelem(machs); mach++)
		if(strcmp(mach->name, m) == 0)
			break;
	if(mach == machs + nelem(machs))
		usage();
	max = (1<<mach->bits) - 1;

	if(initdraw(nil, nil, "tpaint") < 0)
		sysfatal("initdraw: %r");
	if(palfile != nil)
		readpal();
	if((fd = open(file, OREAD)) >= 0){
		readpix(fd);
		close(fd);
	}else{
		wid = strtol(s, &s, 10);
		if(*s++ != 'x')
			usage();
		ht = strtol(s, nil, 10);
		if(wid <= 0 || ht <= 0)
			usage();
		pix = emalloc(wid*ht);
	}
	for(i = 0; i < Ncol; i++)
		setink(i);
	back = allocimage(display, Rect(0,0,1,1), RGB24, 1, 0x777777ff);
	gridc = allocimage(display, Rect(0,0,1,1), RGB24, 1, 0x00ffffff);
	if(back == nil || gridc == nil)
		sysfatal("allocimage: %r");

	einit(Emouse|Ekeyboard);
	layout();
	zoom = Dx(canvasr)/wid;
	if(zoom > Dy(canvasr)/ht)
		zoom = Dy(canvasr)/ht;
	setzoom(zoom);
	flushimage(display, 1);
	for(;;){
		switch(event(&e)){
		case Emouse:
			mouse(&e.mouse);
			break;
		case Ekeyboard:
			key(e.kbdc);
			break;
		}
		flushimage(display, 1);
	}
}
