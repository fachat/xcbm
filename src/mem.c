
#include	<stdio.h>
#include	<stdlib.h>
#include 	<string.h>
#include 	<errno.h>
#include 	<unistd.h>

#include	"log.h"
#include	"types.h"
#include	"alarm.h"
#include	"bus.h"
#include	"cpu.h"
#include 	"mem.h"


#define	MAXLINE	200
	
unsigned char *mem;

/*******************************************************************/

//mt m[16];

//static memmap_t cpumap[16];

/*******************************************************************/

static inline trap_t* add_trap(trap_t ***traplistp, scnt offset, void (*exec)(CPU *cpu, scnt addr), const char *name) {
	trap_t *old = NULL;

	trap_t **traplist = *traplistp;

	if (traplist) {
		old = traplist[offset];
	} else {
		if (exec == NULL) {
			// no traplist and delete - just return
			return NULL;
		}
		traplist = malloc(PAGESIZE * sizeof(trap_t*));
		memset(traplist, 0, PAGESIZE * sizeof(trap_t*));
		*traplistp = traplist;
	}

	if (exec == NULL) {
		// remove
		traplist[offset] = NULL;
	} else {
		traplist[offset] = malloc(sizeof(trap_t));
		traplist[offset]->exec = exec;
		traplist[offset]->name = name;
	}
	return old;
}

trap_t *add_cpu_trap(bank_t *bankp, saddr trapaddr, void (*exec)(CPU *cpu, scnt addr), const char *name) {
	trapaddr &= bankp->mapmask;
        register scnt bank = trapaddr >> 12;
        register scnt offset = trapaddr & 0xfff;
        memmap_t *map = &((memmap_t*)(bankp->map))[bank];
	
	return add_trap(&(map->traplist), offset, exec, name);
}

trap_t *rm_cpu_trap(bank_t *bankp, saddr trapaddr) {
	trapaddr &= bankp->mapmask;
        register scnt bank = trapaddr >> 12;
        register scnt offset = trapaddr & 0xfff;
        memmap_t *cpumap = &((memmap_t*)(bankp->map))[bank];
	
	return add_trap(&(cpumap->traplist), offset, NULL, NULL);
}

trap_t *add_mem_trap(bank_t *bankp, saddr trapaddr, void (*exec)(CPU *cpu, scnt addr), const char *name) {
	trapaddr &= bankp->mapmask;
        register scnt bank = trapaddr >> 12;
        register scnt offset = trapaddr & 0xfff;
        meminfo_t *map = &((meminfo_t*)(bankp->map))[bank];
	
	return add_trap(&(map->traplist), offset, exec, name);
}

trap_t *rm_mem_trap(bank_t *bankp, saddr trapaddr) {
	trapaddr &= bankp->mapmask;
        register scnt bank = trapaddr >> 12;
        register scnt offset = trapaddr & 0xfff;
        meminfo_t *map = &((meminfo_t*)(bankp->map))[bank];
	
	return add_trap(&(map->traplist), offset, NULL, NULL);
}


/*******************************************************************/
/* TODO bank_[mem|cpu]_[peek|poke]() */

void bank_mem_poke(bank_t *bank, saddr addr, scnt val) {
}

scnt bank_mem_peek(bank_t *bankp, saddr addr) {
	addr &= bankp->mapmask;
        register scnt page = addr >> 12;
        register scnt offset = addr & 0xfff;

        meminfo_t *inf = &((meminfo_t*)(bankp->map))[page];

	if (inf->mf_peek != NULL) {
		return (inf->mf_peek(inf, offset));
	}
	if (inf->mt_rd != NULL) {
		return (inf->mt_rd[offset]);
	}
	return addr >> 8;
}

void bank_cpu_poke(bank_t *bank, saddr addr, scnt val) {
}

scnt bank_cpu_peek(bank_t *bankp, saddr addr_in) {
	saddr addr = addr_in & bankp->mapmask;
        register scnt page = addr >> 12;
        register scnt offset = addr & 0xfff;

//	logout(0, "peek %06x (mask %06x) -> %02x, %04x -> memaddr=%06x", 
//		addr_in, bankp->mapmask, page, offset, addr);

        memmap_t *cpumap = &((memmap_t*)(bankp->map))[page];

	if (cpumap->mask && ((offset & cpumap->mask) == cpumap->comp)) {
		if (cpumap->m_peek) {
			return cpumap->m_peek(offset);
		}
	}

	meminfo_t *inf = cpumap->inf;

	if (inf->mf_peek != NULL) {
		return (inf->mf_peek(inf, offset));
	}
	if (inf->mt_rd != NULL) {
		return (inf->mt_rd[offset]);
	}
	return addr >> 8;
}


/*******************************************************************/


int loadrom_int(const char *prefix, const char *filename, uchar *mem, size_t len) {
	FILE *fp;
	size_t nread;
	char fname[MAXLINE];
	int l;

	fname[MAXLINE-1] = 0;
        if(filename[0]=='/') {
              strncpy(fname,filename, MAXLINE-1);
        } else {
              strncpy(fname,prefix, MAXLINE-1);
	      l = strlen(fname);
              if(l < MAXLINE-1 && fname[l-1]!='/') {
			strcat(fname,"/");
			l++;
	      }
              strncat(fname,filename, MAXLINE-1-l);
        }

	logout(0, "Trying to load '%s'", fname);

	errno = 0;
	fp=fopen(fname,"rb");
	if(fp) {
		nread=fread(mem,1,len,fp);
		fclose(fp);		
		if(nread!=len) {
			logout(4,"Read Error reading %s > errno=%d, %s",
				fname, errno, strerror(errno));
		} else {
			logout(0,"Read of %s successful", fname);
		}
	} else {
		logout(4,"Error opening %s > errno=%d, %s",
                        fname, errno, strerror(errno));
	}
	return(errno);
}

static char binprefix[MAXLINE+4];

const char *getbinprefix(void) {
	return binprefix;
}

/* directory of the program. Without a slash in argv0, the shell found it in PATH */
static void find_bindir(char *dir, size_t len, const char *argv0) {
	const char *slash = strrchr(argv0, '/');
	const char *path = getenv("PATH");

	if (slash) {
		while (slash > argv0 && slash[-1] == '/') slash--;	/* "bin//xupet" */
		snprintf(dir, len, "%.*s", (int)(slash - argv0), argv0);
		return;
	}
	while (path && *path) {
		int n = (int)strcspn(path, ":");
		char name[MAXLINE];

		/* an empty entry is the current directory */
		snprintf(dir, len, "%.*s", n ? n : 1, n ? path : ".");
		if (snprintf(name, sizeof(name), "%s/%s", dir, argv0) < (int)sizeof(name)
		    && access(name, X_OK) == 0)
			return;
		path += n;
		if (*path == ':') path++;
	}
	snprintf(dir, len, ".");
}

/*
 * The ROMs are in roms/<emu> next to the directory of the program, e.g.
 * /opt/emu/bin/xupet -> /opt/emu/roms/upet
 */
void setbinprefix(char *emu, char *argv0) {
	char dir[MAXLINE];
	const char *parent = "";
	char *last;

	find_bindir(dir, sizeof(dir), argv0);

	last = strrchr(dir, '/');
	last = last ? last + 1 : dir;
	if (!strcmp(last, ".") || !strcmp(last, "..")) {
		/* "./xupet" or "../xupet": the name of the directory is not known */
		parent = "/..";
	} else if (last > dir) {
		last[-1] = 0;		/* "x/bin" -> "x", "/bin" -> "" (root directory) */
	} else if (*dir) {
		strcpy(dir, ".");	/* "bin" is in the current directory */
	}
	if (snprintf(binprefix, sizeof(binprefix), "%s%s/roms/%s", dir, parent, emu)
	    >= (int)sizeof(binprefix))
		logout(4, "Path of the ROMs is too long: %s", binprefix);
}

int loadrom(const char *prefix, const char *fname, uchar *mem, size_t len) {
	int r;

	r = loadrom_int(prefix, fname, mem, len);
	if (r == 0) {
		return 0;
	}

	r = loadrom_int(binprefix, fname, mem, len);
	if (r == 0) {
		return 0;
	}

	r = loadrom_int("./", fname, mem, len);
	if (r == 0) {
		return 0;
	}

	return r;
}

