/*
 * lipton_kabi_check - on-device kernel <-> vendor module ABI contract checker.
 *
 * Resolves every imported symbol of every prebuilt module found in the given
 * directories against (1) the kernel export table shipped with LiptonKernel
 * (Module.symvers format) or (2) the exporting module inside the same module
 * set, and compares the modversion CRC each module was built with against the
 * CRC actually exported by the provider. Also checks the vermagic tail
 * ("SMP preempt mod_unload modversions aarch64").
 *
 * Exit: 0 = graph closed and every CRC matches, 1 = incompatible, 2 = error.
 *
 * Builds freestanding for the device (-DFREESTANDING, no libc, static) and with
 * libc on the build host (so the same code is regression-tested against the
 * Python reference checker on real module sets).
 */
#ifdef FREESTANDING
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32;
typedef unsigned long u64; typedef long s64; typedef unsigned long size_t;
static inline s64 sc6(u64 n, u64 a, u64 b, u64 c, u64 d, u64 e, u64 f)
{
	register u64 x8 __asm__("x8") = n, x0 __asm__("x0") = a, x1 __asm__("x1") = b,
		x2 __asm__("x2") = c, x3 __asm__("x3") = d, x4 __asm__("x4") = e, x5 __asm__("x5") = f;
	__asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory", "cc");
	return (s64)x0;
}
#define AT_FDCWD (-100)
static s64 p_openat(int dfd, const char *p, int fl) { return sc6(56, (u64)(s64)dfd, (u64)p, (u64)fl, 0, 0, 0); }
static s64 p_close(int fd) { return sc6(57, (u64)(s64)fd, 0, 0, 0, 0, 0); }
static s64 p_read(int fd, void *b, size_t n) { return sc6(63, (u64)(s64)fd, (u64)b, n, 0, 0, 0); }
static s64 p_write(int fd, const void *b, size_t n) { return sc6(64, (u64)(s64)fd, (u64)b, n, 0, 0, 0); }
static s64 p_getdents(int fd, void *b, size_t n) { return sc6(61, (u64)(s64)fd, (u64)b, n, 0, 0, 0); }
static s64 p_lseek_end(int fd) { return sc6(62, (u64)(s64)fd, 0, 2, 0, 0, 0); }
static s64 p_lseek_set(int fd) { return sc6(62, (u64)(s64)fd, 0, 0, 0, 0, 0); }
static int p_is_dir(int dfd, const char *p)
{
	u8 st[128];
	if (sc6(79, (u64)(s64)dfd, (u64)p, (u64)st, 0x100 /* AT_SYMLINK_NOFOLLOW */, 0, 0) < 0)
		return -1;
	u32 mode = *(u32 *)(st + 16); /* st_mode offset on arm64 struct stat */
	return (mode & 0170000) == 0040000 ? 1 : 0;
}
static void *p_mmap(size_t len)
{
	s64 r = sc6(222, 0, len, 3, 0x22, (u64)-1, 0);
	return (r < 0 && r > -4096) ? (void *)0 : (void *)r;
}
static void p_munmap(void *a, size_t len) { sc6(215, (u64)a, len, 0, 0, 0, 0); }
static void p_exit(int c) { sc6(94, (u64)(s64)c, 0, 0, 0, 0, 0); for (;;) {} }
void *memcpy(void *d, const void *s, size_t n) { u8 *a = d; const u8 *b = s; while (n--) *a++ = *b++; return d; }
void *memset(void *d, int v, size_t n) { u8 *a = d; while (n--) *a++ = (u8)v; return d; }
#define O_RDONLY 0
#define O_DIRECTORY 040000
#define O_CLOEXEC 02000000
#else
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
typedef unsigned char u8; typedef unsigned short u16; typedef unsigned int u32;
typedef unsigned long u64; typedef long s64;
static s64 p_openat(int dfd, const char *p, int fl) { return openat(dfd, p, fl); }
static s64 p_close(int fd) { return close(fd); }
static s64 p_read(int fd, void *b, size_t n) { return read(fd, b, n); }
static s64 p_write(int fd, const void *b, size_t n) { return write(fd, b, n); }
static s64 p_getdents(int fd, void *b, size_t n) { return syscall(SYS_getdents64, fd, b, n); }
static s64 p_lseek_end(int fd) { return lseek(fd, 0, SEEK_END); }
static s64 p_lseek_set(int fd) { return lseek(fd, 0, SEEK_SET); }
static int p_is_dir(int dfd, const char *p)
{
	struct stat st;
	if (fstatat(dfd, p, &st, AT_SYMLINK_NOFOLLOW) < 0) return -1;
	return S_ISDIR(st.st_mode) ? 1 : 0;
}
static void *p_mmap(size_t len)
{
	void *r = mmap(0, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	return r == MAP_FAILED ? 0 : r;
}
static void p_munmap(void *a, size_t len) { munmap(a, len); }
static void p_exit(int c) { exit(c); }
#endif

/* ---------------- small helpers ---------------- */
static size_t slen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
static int seq(const char *a, const char *b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static int sstarts(const char *s, const char *p) { while (*p) if (*s++ != *p++) return 0; return 1; }

static char obuf[8192]; static size_t olen;
static void oflush(void) { if (olen) p_write(1, obuf, olen); olen = 0; }
static void ostr(const char *s) { while (*s) { if (olen == sizeof(obuf)) oflush(); obuf[olen++] = *s++; } }
static void onum(u64 v) { char t[24]; int i = 0; if (!v) t[i++] = '0'; while (v) { t[i++] = '0' + v % 10; v /= 10; } while (i) { char c[2] = { t[--i], 0 }; ostr(c); } }
static void ohex(u32 v) { char t[11] = "0x00000000"; for (int i = 9; i >= 2; i--) { t[i] = "0123456789abcdef"[v & 15]; v >>= 4; } ostr(t); }
static void die(const char *m) { ostr("LIPTON_KABI: ERROR "); ostr(m); ostr("\n"); oflush(); p_exit(2); }

/* ---------------- arena ---------------- */
static u8 *arena; static size_t arena_used, arena_cap;
static void *alloc(size_t n)
{
	n = (n + 7) & ~7UL;
	if (arena_used + n > arena_cap) die("out of memory");
	void *p = arena + arena_used; arena_used += n; return p;
}
static char *sdup(const char *s, size_t n) { char *d = alloc(n + 1); memcpy(d, s, n); d[n] = 0; return d; }

/* ---------------- file reading ---------------- */
static u8 *fbuf; static size_t fcap;
static s64 read_file(int dfd, const char *name, u8 **out)
{
	int fd = (int)p_openat(dfd, name, O_RDONLY | O_CLOEXEC);
	if (fd < 0) return -1;
	s64 sz = p_lseek_end(fd);
	if (sz < 0 || p_lseek_set(fd) < 0) { p_close(fd); return -1; }
	if ((size_t)sz + 1 > fcap) {
		if (fbuf) p_munmap(fbuf, fcap);
		fcap = ((size_t)sz + 1 + 0xFFFFF) & ~0xFFFFFUL;
		fbuf = p_mmap(fcap);
		if (!fbuf) die("mmap file buffer");
	}
	s64 got = 0;
	while (got < sz) { s64 r = p_read(fd, fbuf + got, (size_t)(sz - got)); if (r <= 0) break; got += r; }
	p_close(fd);
	fbuf[got] = 0; *out = fbuf; return got;
}

/* ---------------- symbol table ---------------- */
#define HBITS 17
#define HSIZE (1u << HBITS)
struct sym { const char *name; u32 crc; int prov; };   /* prov: -1 kernel, >=0 module index */
static struct sym *htab;
static u32 hstr(const char *s) { u32 h = 2166136261u; while (*s) { h ^= (u8)*s++; h *= 16777619u; } return h; }
static struct sym *hfind(const char *n, int create)
{
	u32 i = hstr(n) & (HSIZE - 1);
	for (u32 k = 0; k < HSIZE; k++, i = (i + 1) & (HSIZE - 1)) {
		if (!htab[i].name) { if (!create) return 0; htab[i].name = n; return &htab[i]; }
		if (seq(htab[i].name, n)) return &htab[i];
	}
	die("symbol table full");
	return 0;
}

/* ---------------- modules ---------------- */
struct imp { const char *name; u32 crc; };
struct mod {
	const char *path, *file, *group, *vermagic;
	struct imp *imps; u32 nimps;
	const char **undef; u32 nundef;
};
#define MAXMODS 4096
static struct mod mods[MAXMODS]; static int nmods;

static int have_mod(const char *file) { for (int i = 0; i < nmods; i++) if (seq(mods[i].file, file)) return 1; return 0; }

struct sh { u32 name, type; u64 flags, addr, off, size; u32 link, info; u64 align, entsize; };

static void parse_ko(const char *group, const char *dirpath, int dfd, const char *fname)
{
	u8 *d; s64 n = read_file(dfd, fname, &d);
	if (n < 64 || d[0] != 0x7f || d[1] != 'E' || d[2] != 'L' || d[3] != 'F' || d[4] != 2 || d[5] != 1 ||
	    *(u16 *)(d + 18) != 183) die("invalid or unreadable AArch64 module");
	if (have_mod(fname)) return;               /* earlier group wins (load order) */
	if (nmods >= MAXMODS) die("too many modules");
	u64 shoff = *(u64 *)(d + 40); u16 shentsize = *(u16 *)(d + 58), shnum = *(u16 *)(d + 60), shstrndx = *(u16 *)(d + 62);
	if (shentsize != sizeof(struct sh) || shoff > (u64)n ||
	    (u64)shnum * shentsize > (u64)n - shoff || shstrndx >= shnum)
		die("invalid ELF section table");
	struct sh *s = alloc(sizeof(struct sh) * shnum);
	for (u32 i = 0; i < shnum; i++) memcpy(&s[i], d + shoff + (u64)i * shentsize, sizeof(struct sh));
	if (s[shstrndx].off >= (u64)n || s[shstrndx].size > (u64)n - s[shstrndx].off)
		die("invalid ELF section names");
	const char *shstr = (const char *)d + s[shstrndx].off;
	struct mod *m = &mods[nmods];
	memset(m, 0, sizeof(*m));
	m->group = group;
	m->file = sdup(fname, slen(fname));
	size_t dl = slen(dirpath), fl = slen(fname);
	char *pp = alloc(dl + fl + 2); memcpy(pp, dirpath, dl); pp[dl] = '/'; memcpy(pp + dl + 1, fname, fl + 1); m->path = pp;
	m->vermagic = "";
	for (u32 i = 0; i < shnum; i++) {
		if (s[i].name >= s[shstrndx].size) die("bad section name");
		const char *sn = shstr + s[i].name;
		if (s[i].type == 8) continue; /* SHT_NOBITS */
		if (s[i].off > (u64)n || s[i].size > (u64)n - s[i].off) die("bad section bounds");
		if (seq(sn, "__versions")) {
			if (s[i].size % 64) die("bad symbol version table");
			u32 cnt = (u32)(s[i].size / 64);
			m->imps = alloc(sizeof(struct imp) * (cnt ? cnt : 1));
			for (u32 k = 0; k < cnt; k++) {
				u8 *e = d + s[i].off + (u64)k * 64;
				const char *nm = (const char *)e + 8;
				size_t l = 0; while (l < 56 && nm[l]) l++;
				if (!l) continue;
				m->imps[m->nimps].crc = (u32)(*(u64 *)e);
				m->imps[m->nimps].name = sdup(nm, l);
				m->nimps++;
			}
		} else if (seq(sn, ".modinfo")) {
			const char *p = (const char *)d + s[i].off, *end = p + s[i].size;
			while (p < end) {
				if (sstarts(p, "vermagic=")) m->vermagic = sdup(p + 9, slen(p + 9));
				p += slen(p) + 1;
			}
		}
	}
	for (u32 i = 0; i < shnum; i++) {
		if (s[i].type != 2 /* SHT_SYMTAB */) continue;
		if (s[i].link >= shnum || s[s[i].link].type != 3 || s[i].size % 24)
			die("invalid symbol table");
		const char *strtab = (const char *)d + s[s[i].link].off;
		u32 cnt = (u32)(s[i].size / 24);
		m->undef = alloc(sizeof(char *) * (cnt ? cnt : 1));
		for (u32 k = 0; k < cnt; k++) {
			u8 *e = d + s[i].off + (u64)k * 24;
			u32 stn = *(u32 *)e; u8 info = e[4]; u16 shndx = *(u16 *)(e + 6); u64 val = *(u64 *)(e + 8);
			if (!stn) continue;
			if (stn >= s[s[i].link].size) die("invalid symbol name");
			const char *nm = strtab + stn;
			if (shndx == 0 && ((info >> 4) == 1 || (info >> 4) == 2)) {
				m->undef[m->nundef++] = sdup(nm, slen(nm));
			} else if (sstarts(nm, "__crc_")) {
				u32 crc;
				if (shndx == 0xFFF1) crc = (u32)val;
				else if (shndx < shnum && s[shndx].type != 8 &&
					 val < s[shndx].size && s[shndx].size - val >= 4)
					crc = *(u32 *)(d + s[shndx].off + val);
				else continue;
				const char *sym = sdup(nm + 6, slen(nm + 6));
				struct sym *h = hfind(sym, 1);
				if (h->name == sym) { h->crc = crc; h->prov = nmods; }  /* kernel exports were inserted first and win */
			}
		}
	}
	if (!m->nimps) die("module lacks __versions");
	nmods++;
}

struct dirent64 { u64 ino; s64 off; u16 reclen; u8 type; char name[]; };
static void walk(const char *group, const char *path, int depth)
{
	if (depth > 8) die("module directory depth exceeded");
	int fd = (int)p_openat(AT_FDCWD, path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (fd < 0) die("module directory unavailable");
	char *buf = alloc(16384);  /* small leak per directory, fine */
	for (;;) {
		s64 r = p_getdents(fd, buf, 16384);
		if (r < 0) die("cannot read module directory");
		if (!r) break;
		for (s64 off = 0; off < r;) {
			struct dirent64 *e = (struct dirent64 *)(buf + off);
			off += e->reclen;
			if (e->name[0] == '.' && (!e->name[1] || (e->name[1] == '.' && !e->name[2]))) continue;
			size_t l = slen(e->name);
			int isdir = (e->type == 4) ? 1 : (e->type == 0 ? p_is_dir(fd, e->name) : 0);
			if (isdir == 1) {
				size_t pl = slen(path);
				char *sub = alloc(pl + l + 2); memcpy(sub, path, pl); sub[pl] = '/'; memcpy(sub + pl + 1, e->name, l + 1);
				walk(group, sub, depth + 1);
			} else if (isdir == 0 && l > 3 && e->name[l - 3] == '.' && e->name[l - 2] == 'k' && e->name[l - 1] == 'o') {
				parse_ko(group, path, fd, e->name);
			}
		}
	}
	p_close(fd);
}

static void load_symvers(const char *path)
{
	u8 *d; s64 n = read_file(AT_FDCWD, path, &d);
	if (n < 0) die("cannot read kernel symbol table");
	char *p = (char *)d, *end = p + n;
	while (p < end) {
		char *line = p; while (p < end && *p != '\n') p++;
		char *le = p; if (p < end) p++;
		/* 0xCRC \t name \t ... */
		char *t1 = line; while (t1 < le && *t1 != '\t') t1++;
		if (t1 >= le) continue;
		char *nm = t1 + 1, *t2 = nm; while (t2 < le && *t2 != '\t') t2++;
		u32 crc = 0; char *c = line; if (c[0] == '0' && (c[1] == 'x' || c[1] == 'X')) c += 2;
		for (; c < t1; c++) { u32 v = (*c >= '0' && *c <= '9') ? *c - '0' : ((*c | 32) - 'a' + 10); crc = crc * 16 + v; }
		struct sym *h = hfind(sdup(nm, (size_t)(t2 - nm)), 1);
		h->crc = crc; h->prov = -1;
	}
}

static const char *vtail(const char *v) { while (*v && *v != ' ') v++; while (*v == ' ') v++; return v; }

int main(int argc, char **argv)
{
	arena_cap = 512UL << 20; arena = p_mmap(arena_cap);
	if (!arena) die("mmap arena");
	htab = alloc(sizeof(struct sym) * HSIZE);
	memset(htab, 0, sizeof(struct sym) * HSIZE);
	const char *ktail = 0; int quiet = 0, maxshow = 8;
	int nk = 0;
	for (int i = 1; i < argc; i++) {
		if (seq(argv[i], "-k") && i + 1 < argc) { load_symvers(argv[++i]); nk++; }
		else if (seq(argv[i], "-v") && i + 1 < argc) ktail = argv[++i];
		else if (seq(argv[i], "-q")) quiet = 1;
	}
	if (!nk || !ktail) die("usage: lipton_kabi_check -k kernel.symvers [-k ...] -v 'SMP preempt mod_unload modversions aarch64' [-q] -m LABEL=DIR ...");
	for (int i = 1; i < argc; i++) {
		if (seq(argv[i], "-m") && i + 1 < argc) {
			char *spec = argv[++i], *eq = spec; while (*eq && *eq != '=') eq++;
			if (!*eq) die("-m expects LABEL=DIR");
			*eq = 0; walk(spec, eq + 1, 0);
		}
	}
	u64 bad = 0, mis = 0, unres = 0, badmagic = 0;
	for (int i = 0; i < nmods; i++) {
		struct mod *m = &mods[i];
		u32 mm = 0, uu = 0; int bm = !seq(vtail(m->vermagic), ktail);
		for (u32 k = 0; k < m->nimps; k++) {
			struct sym *h = hfind(m->imps[k].name, 0);
			if (!h) {
				if (!quiet && uu < (u32)maxshow) { ostr("  UNRESOLVED "); ostr(m->file); ostr(" "); ostr(m->imps[k].name); ostr("\n"); }
				uu++;
			} else if (h->crc != m->imps[k].crc) {
				if (!quiet && mm < (u32)maxshow) {
					ostr("  CRC "); ostr(m->file); ostr(" "); ostr(m->imps[k].name); ostr(" module="); ohex(m->imps[k].crc);
					ostr(" provider="); ohex(h->crc); ostr(" "); ostr(h->prov < 0 ? "vmlinux" : mods[h->prov].file); ostr("\n");
				}
				mm++;
			}
		}
		for (u32 k = 0; k < m->nundef; k++) {
			int listed = 0;
			for (u32 j = 0; j < m->nimps && !listed; j++) if (seq(m->imps[j].name, m->undef[k])) listed = 1;
			if (!listed && !hfind(m->undef[k], 0)) {
				if (!quiet && uu < (u32)maxshow) { ostr("  UNRESOLVED "); ostr(m->file); ostr(" "); ostr(m->undef[k]); ostr("\n"); }
				uu++;
			}
		}
		if (bm && !quiet) { ostr("  VERMAGIC "); ostr(m->file); ostr(" '"); ostr(m->vermagic); ostr("'\n"); }
		if (mm || uu || bm) {
			bad++;
			if (!quiet) { ostr("BAD "); ostr(m->group); ostr(":"); ostr(m->file); ostr(" crc="); onum(mm); ostr(" unresolved="); onum(uu); ostr("\n"); }
		}
		mis += mm; unres += uu; badmagic += bm;
	}
	if (nmods == 0) {
		ostr("LIPTON_KABI: modules=0 RESULT=NO_MODULES_FOUND\n");
		oflush();
		p_exit(2);
	}
	ostr("LIPTON_KABI: modules="); onum((u64)nmods); ostr(" bad="); onum(bad); ostr(" crc_mismatch="); onum(mis);
	ostr(" unresolved="); onum(unres); ostr(" bad_vermagic="); onum(badmagic); ostr(bad ? " RESULT=INCOMPATIBLE\n" : " RESULT=COMPATIBLE\n");
	oflush();
	p_exit(bad ? 1 : 0);
	return 0;
}

#ifdef FREESTANDING
__asm__(".global _start\n_start:\n mov x29, #0\n ldr x0, [sp]\n add x1, sp, #8\n bl main\n mov x8, #94\n svc #0\n");
#endif
