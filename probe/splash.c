/* SPDX-License-Identifier: Apache-2.0 */
static unsigned char capsule_luma(int x, int y)
{
	static const unsigned char glyph[10][7] = {
		{15,16,16,16,16,16,15}, {14,17,17,31,17,17,17},
		{30,17,17,30,16,16,16}, {15,16,16,14,1,1,30},
		{17,17,17,17,17,17,14}, {16,16,16,16,16,16,31},
		{31,16,16,30,16,16,31}, {0}, {14,17,17,17,17,17,14},
		{15,16,16,14,1,1,30}
	};
	static const int half[] = {9,25,43,19,7};
	int dx = x-540, dy = y-838, u = dx-dy, v = dx+dy;
	int i, d, h;
	if (y>=1090 && y<1153 && x>=234 && x<306+9*63) {
		int col = (x-234)/63;
		int bit = (x-234)%63/9;
		if (col<10 && bit<5 && (glyph[col][(y-1090)/9] & (16>>bit)))
			return 245;
	}
	u = (u<0 ? -u : u) - 123;
	if (u<0)
		u=0;
	d=u*u+v*v;
	if (d>=20808)
		return 0;
	for (i=0;i<5;i++) {
		int a=dx-(i-2)*23;
		h=(dy<0 ? -dy : dy)-half[i];
		if (h<0)
			h=0;
		if (a*a+h*h<=49)
			return 0;
	}
	return d<20400 ? 250 : (20808-d)*250/408;
}
