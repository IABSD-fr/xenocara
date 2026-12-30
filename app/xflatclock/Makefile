.include <bsd.xconf.mk>

PROG=	xflatclock
MAN=	xflatclock.1

CFLAGS+=	-Wall -Wextra
CPPFLAGS+=	-I${X11BASE}/include

LDADD+=	-L${X11BASE}/lib -lXi -lXrender -lXext -lX11 -lxcb -lXau -lXdmcp -lm

MANDIR=	${X11BASE}/man/man

obj: _xenocara_obj

.include <bsd.prog.mk>
.include <bsd.xorg.mk>
