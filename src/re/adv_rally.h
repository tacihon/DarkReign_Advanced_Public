/* rally_marker: 8-bit (palettized) rally point / exit point marker
   - an animated dashed line from the building to the point (dashes move towards the flag)
   - a fluttering flag (3 frames, drawn from pixel data, no game art), with a soft shadow

   Taken from the Dark Reign (GOG) patch (drext.c). Plain C, no dependencies.
   Works on any 8-bit surface with a 256-colour palette: colours are matched to the
   nearest palette entries, shadows darken the pixels underneath. */
#pragma once

namespace dk::adv {

typedef struct {
    unsigned char *pix;          /* first pixel of the surface */
    int pitch;                   /* bytes per row */
    int x0, y0, x1, y1;          /* clip rectangle: x0 <= x < x1, y0 <= y < y1 */
} RmSurf;

/* the current palette: 256 entries of r, g, b (0..255), 'stride' bytes apart (3 for RGB, 4 for RGBX / PALETTEENTRY).
   Call it again whenever the palette changes; the colour caches are rebuilt only when it really did.
   skip: optional 256 flags, entries never to be used (colour cycling: water, blinking lights); may be 0. */
void rm_set_palette(const unsigned char *pal, int stride, const unsigned char *skip);

/* one frame of the marker. (bx, by): start of the line (the building), (fx, fy): the point on the ground
   (foot of the flag pole), ms: a millisecond clock (GetTickCount()), drives both animations. */
void rm_draw(RmSurf *s, int bx, int by, int fx, int fy, unsigned ms);

/* the pieces, for drawing several markers (lines first, then the flags over them) */
void rm_line(RmSurf *s, int bx, int by, int fx, int fy, unsigned ms);
void rm_flag(RmSurf *s, int fx, int fy, unsigned ms);

} // namespace dk::adv
