/*****************************************************************************
 *                                                                           *
 *    ELWWX  Weather                                                v1.02    *
 *                                                                           *
 *    Current conditions and a 7 day forecast from open-meteo.com, for the   *
 *    user's own location (account location field, which ELWIPLOC can fill   *
 *    in), any place they ask for, or the BBS's own place.  Registers text   *
 *    variables so SysOps can put weather in menus and messages, and the     *
 *    /weather and /forecast global commands.                                *
 *                                                                           *
 *    Initial development: Rick Hadsall, December 2026                       *
 *                                                                           *
 * Copyright (C) 2026 Rick Hadsall.  All Rights Reserved.                    *
 *                                                                           *
 * This program is free software: you can redistribute it and/or modify      *
 * it under the terms of the GNU Affero General Public License as published  *
 * by the Free Software Foundation, either version 3 of the License, or      *
 * (at your option) any later version.                                       *
 *                                                                           *
 * This program is distributed in the hope that it will be useful,           *
 * but WITHOUT ANY WARRANTY; without even the implied warranty of            *
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the              *
 * GNU Affero General Public License for more details.                       *
 *                                                                           *
 * You should have received a copy of the GNU Affero General Public License  *
 * along with this program. If not, see <https://www.gnu.org/licenses/>.     *
 *                                                                           *
 ****************************************************************************/

/*
   How it works
   ------------
   Nothing here ever waits on the network.  A lookup is two HTTP requests,
   both made with the engine's own HTTP client (GALHTTP), whose callbacks
   arrive later on the main thread:

     1. geocoding-api.open-meteo.com   place text -> latitude, longitude
     2. api.open-meteo.com             coordinates -> now + 7 days (metric)

   The callbacks only record what arrived.  The 2 second kick (wxpump) issues
   the second request and writes any output, so the HTTP client is never
   re-entered from inside its own callback.  Everything is fetched in metric
   and converted when it is shown, so one cached entry serves every user
   whatever units they see.

   All the art and wording are in ELWWX.MSG.  The grid layout of the forecast
   is built here so that a column is always 10 cells wide; tiles are 9 columns
   by 5 rows and are copied as they are from the MSG file.
*/

#include "gcomm.h"
#include "majorbbs.h"
#include "elwwx.h"
#include "dns.h"
#include "tcpip.h"
#include "http.h"
#include "cJSON.h"
#include <time.h>
#include <math.h>
#include <ctype.h>
#include <stdarg.h>

#ifdef GCDOS                        /* free() must release the engine's heap */
#define free(p) galfree(p)          /* (where alczer() got it from)          */
#endif

/* The Microsoft CRT flags sprintf/sscanf as unsafe; Borland has no _s       */
/* versions.  Each compiler gets its own, through these two names.           */
#ifdef __BORLANDC__
#define wxsscanf sscanf
#else
#define wxsscanf sscanf_s
#endif

#define WXQLEN     64               /* place text / cache key size          */
#define WXCACHESZ  24               /* places kept in memory                */
#define WXNDAYS    7                /* days in the forecast                 */
#define WXTILEW    9                /* tile width in columns                */
#define WXTILEH    5                /* tile height in rows                  */
#define WXROWSZ    1536             /* one rendered screen row              */
#define WXTVSZ     96               /* text variable buffer                 */
#define WXPUMPSEC  2                /* kick interval                        */
#define WXFAILSEC  300              /* quiet time after a failed auto lookup*/

/* what a channel is doing */
#define WXS_IDLE   0
#define WXS_GEO    1                /* geocode request in flight            */
#define WXS_WX     2                /* forecast request in flight           */
#define WXS_NEEDWX 3                /* geocoded: pump must ask for weather  */
#define WXS_NEEDBB 4                /* not found: pump retries with BBS loc */
#define WXS_SHOW   5                /* data is cached: pump shows it        */
#define WXS_NOTFND 6                /* tell the user it wasn't found        */
#define WXS_FAIL   7                /* tell the user the service failed     */
#define WXS_PICK   8                /* several places match: show the list  */

/* what to show when data arrives */
#define WXW_NONE   0
#define WXW_NOW    1
#define WXW_FCST   2

/* module substates */
#define WXM_MENU   1                /* at the current-conditions prompt     */
#define WXM_ASKF   2                /* asked for a place, then forecast     */
#define WXM_ASKL   3                /* asked for a place, then conditions   */
#define WXM_PAUSE  4                /* forecast on screen, waiting for ENTER*/
#define WXM_WAIT   5                /* waiting on the network               */
#define WXM_PICK   6                /* "did you mean": waiting for a number */
#define WXM_SET    7                /* SysOp at the settings screen         */
#define WXM_SETV   8                /* SysOp typing a new setting value     */

#define WXSETKEY   "SETTINGS"       /* key of the one settings record       */
#define WXSETVER   1                /* settings record version              */

#define WXMAXC     8                /* places offered in a "did you mean"   */

#define WXU_AUTO   0
#define WXU_METRIC 1
#define WXU_IMPER  2

struct wxloc {                      /* where                                */
    CHAR name[48];                  /* "Asheville, North Carolina, US"      */
    CHAR cc[3];                     /* country code, upper case             */
    double lat;
    double lon;
};

struct wxnow {                      /* current conditions, metric           */
    CHAR when[20];                  /* local time, ISO "2026-12-18T15:42"   */
    INT code;                       /* WMO weather code                     */
    INT isday;
    INT hum;
    INT wdir;
    double temp;
    double feels;
    double wind;                    /* km/h                                 */
    double press;                   /* hPa                                  */
};

struct wxday {                      /* one forecast day, metric             */
    CHAR date[11];                  /* "2026-12-18"                         */
    CHAR rise[6];                   /* "07:23"                              */
    CHAR set[6];                    /* "17:06"                              */
    INT code;
    INT pop;                        /* chance of precipitation, percent     */
    INT wdir;
    double hi;
    double lo;
    double wind;                    /* km/h                                 */
};

struct wxdata {                     /* one cached place                     */
    CHAR key[WXQLEN];               /* normalised text the user asked for   */
    time_t stamp;                   /* when it was fetched; 0 = empty slot  */
    GBOOL fallback;                 /* this is the BBS place, not theirs    */
    struct wxloc loc;
    struct wxnow now;
    struct wxday day[WXNDAYS];
    INT ndays;
};

/* ELWWXCF.DAT: the one record of settings changed online.  A zero or empty */
/* field means "use the value in ELWWX.MSG".  Packed, and built from types   */
/* that are the same size in the DOS and 32 bit builds.                      */
#pragma pack(1)
struct wxset {
    CHAR key[10];                   /* WXSETKEY                             */
    SHORT version;                  /* WXSETVER                             */
    SHORT cachemin;                 /* minutes, 0 = ELWWX.MSG               */
    CHAR units[10];                 /* AUTO/METRIC/IMPERIAL, "" = ELWWX.MSG */
    CHAR bbsloc[WXQLEN];            /* BBS location, "" = ELWWX.MSG         */
    CHAR editor[UIDSIZ];            /* who last changed it                  */
    CHAR spare[82];                 /* carve new fields out of here         */
};
#pragma pack()

struct wxusr {                      /* per channel (never in the VDA)       */
    INT stage;                      /* WXS_*                                */
    INT want;                       /* WXW_*                                */
    INT units;                      /* WXU_*                                */
    INT tryn;                       /* 0 user's place, 1 BBS place          */
    GBOOL global;                   /* started by /weather or /forecast     */
    GBOOL gpause;                   /* next input line ends a /forecast     */
    GBOOL autoq;                    /* query came from the account field    */
    CHAR query[WXQLEN];             /* text being looked up                 */
    CHAR key[WXQLEN];               /* what this user is looking at         */
    INT dwant;                      /* a request waiting for the channel    */
    GBOOL dauto;                    /*   ... and whether it is their own    */
    CHAR dtext[WXQLEN];             /*   ... the place text                 */
    time_t nextauto;                /* no automatic lookup before this      */
    struct wxloc loc;               /* geocode result in transit            */
    struct wxloc cand[WXMAXC];      /* places offered to choose from        */
    INT ncand;                      /*   ... how many                       */
    INT pwant;                      /*   ... what to show once one is chosen */
    GBOOL pglobal;                  /*   ... and whether it was a global cmd */
    GBOOL gpick;                    /* next input line answers the list     */
    INT setno;                      /* setting the SysOp is changing, 1-3   */
    GBOOL moved;                    /* BBS location changed in settings     */
    struct URL *url;                /* request in flight                    */
};

static HMCVFILE wxmsg;              /* ELWWX.MCV                            */
static CHAR *wxtxt[WXTBLNK + 1];    /* message text copied at init (see wxmsgline) */
static INT wxcachemin;              /* WXCACHE option                       */
static CHAR wxunitopt[16];          /* WXUNITS option                       */
static CHAR wxbbsplace[WXQLEN];     /* WXBBSLOC option                      */
static INT wxmsgcache;              /* the three values as ELWWX.MSG has    */
static CHAR wxmsgunits[16];         /*   them; wxapply() lays the online    */
static CHAR wxmsgplace[WXQLEN];     /*   settings over these                */
static struct wxset wxcfg;          /* copy of the settings record          */
static DFAFILE *wxcfgf;             /* ELWWXCF.DAT, NULL if there is none   */
static INT wxstt;                   /* our module state                     */
static struct wxdata wxcache[WXCACHESZ];
static VOID *wxublk;                /* one struct wxusr per channel: over   */
                                    /* 64K in all, so an alcblok() region   */
#define WXU(chan) ((struct wxusr *)ptrblok(wxublk, (USHORT)(chan)))

/* function declarations */
GBOOL wxlogon(VOID);
GBOOL wxlogoff(VOID);
VOID wxhangup(VOID);
VOID wxshutdown(VOID);
static GBOOL wxmain(VOID);
INT wxglobal(VOID);
VOID wxpump(VOID);
VOID wxhttp(struct URL *url);

#ifdef GCDOS                       /* cJSON must not use the runtime heap: */
static VOID *wxjalloc(size_t n);   /* malloc() fails inside a DOS DLL       */
static VOID wxjfree(VOID *p);
#endif
VOID wxend(VOID);
static GBOOL wxsysop(VOID);
static VOID wxapply(VOID);
static VOID wxcfgload(VOID);

struct module wxmod = {             /* module interface block               */
    "",                             /*    name used to refer to this module */
    wxlogon,                        /*    user logon supplemental routine   */
    wxmain,                         /*    input routine if selected         */
    NULL,                           /*    status-input routine if selected  */
    NULL,                           /*    "injoth" routine for this module  */
    wxlogoff,                       /*    user logoff supplemental routine  */
    wxhangup,                       /*    hangup (lost carrier) routine     */
    NULL,                           /*    midnight cleanup routine          */
    NULL,                           /*    delete-account routine            */
    wxshutdown                      /*    finish-up (sys shutdown) routine  */
};

/* ------------------------------------------------------------------------ */
/* small utilities                                                          */
/* ------------------------------------------------------------------------ */

/* wxfmt - sprintf into a buffer of known size */
static VOID
wxfmt(CHAR *buf, INT size, const CHAR *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
#ifdef __BORLANDC__
    (VOID)size;                     /* callers size their buffers for the output */
    vsprintf(buf, fmt, ap);
#else
    vsprintf_s(buf, (size_t)size, fmt, ap);
#endif
    va_end(ap);
}

/* wxkey - make the cache key: lower case, trimmed, single spaces */
static VOID
wxkey(CHAR *dst, INT size, const CHAR *src)
{
    INT n = 0;
    GBOOL sp = FALSE;

    while (*src == ' ') src++;
    while (*src != '\0' && n < size - 1) {
        if (*src == ' ' || *src == '\t') {
            sp = TRUE;
        } else {
            if (sp && n > 0 && n < size - 2) dst[n++] = ' ';
            sp = FALSE;
            dst[n++] = (CHAR)tolower((UCHAR)*src);
        }
        src++;
    }
    dst[n] = '\0';
}

/* wxenc - percent-encode text for a URL query */
static VOID
wxenc(CHAR *dst, INT size, const CHAR *src)
{
    static const CHAR hex[] = "0123456789ABCDEF";
    INT n = 0;

    while (*src != '\0' && n < size - 4) {
        UCHAR c = (UCHAR)*src++;
        if (isalnum(c) || c == '-' || c == '.' || c == '_') {
            dst[n++] = (CHAR)c;
        } else if (c == ' ') {
            dst[n++] = '+';
        } else {
            dst[n++] = '%';
            dst[n++] = hex[c >> 4];
            dst[n++] = hex[c & 15];
        }
    }
    dst[n] = '\0';
}

/* wxround - nearest whole number */
static INT
wxround(double x)
{
    return (INT)floor(x + 0.5);
}

/* wxline - copy line n (from 0) of a multi-line message into out.  The    */
/* engine's compiled messages end a line with a bare CR; the source MSG has */
/* CR LF.  Accept CR, LF or either pair as one line break.                  */
static VOID
wxline(const CHAR *msg, INT n, CHAR *out, INT size)
{
    INT o = 0;

    out[0] = '\0';
    if (msg == NULL) return;
    while (n > 0 && *msg != '\0') {
        if (*msg == '\r' || *msg == '\n') {
            CHAR first = *msg++;

            if ((*msg == '\r' || *msg == '\n') && *msg != first) msg++;
            n--;
        } else {
            msg++;
        }
    }
    while (*msg != '\0' && *msg != '\r' && *msg != '\n' && o < size - 1) {
        out[o++] = *msg++;
    }
    out[o] = '\0';
}

/* wxmsgline - line n of message number msgno.  The text was copied at     */
/* init: text variables run in the middle of prfmsg(), and calling         */
/* getmsg() from there could trample the message being built.              */
static VOID
wxmsgline(INT msgno, INT n, CHAR *out, INT size)
{
    wxline((msgno >= WXDAYS && msgno <= WXTBLNK) ? wxtxt[msgno] : NULL, n, out, size);
}

/* wxlooksip - TRUE if the text is an address and not a place */
static GBOOL
wxlooksip(const CHAR *s)
{
    GBOOL any = FALSE;

    for (; *s != '\0'; s++) {
        if (isdigit((UCHAR)*s) || *s == '.' || *s == ':') {
            any = TRUE;
        } else if (!isxdigit((UCHAR)*s)) {
            return FALSE;
        }
    }
    return any;
}

/* wxinlist - is the 2 letter country code in a space separated list */
static GBOOL
wxinlist(const CHAR *cc, const CHAR *list)
{
    return cc[0] != '\0' && strstr(list, cc) != NULL;
}

/* wxmetric - which units does this channel see for a place in country cc */
static GBOOL
wxmetric(INT chan, const CHAR *cc)
{
    CHAR opt[16];

    if (WXU(chan)->units == WXU_METRIC) return TRUE;
    if (WXU(chan)->units == WXU_IMPER) return FALSE;
    stlcpy(opt, wxunitopt, sizeof(opt));
    if (sameas(opt, "METRIC")) return TRUE;
    if (sameas(opt, "IMPERIAL")) return FALSE;
    return !wxinlist(cc, "US LR MM BS BZ KY PW PR GU VI AS MP FM MH ");
}

/* wx12h - does this country read the clock in 12 hour time */
static GBOOL
wx12h(const CHAR *cc)
{
    return wxinlist(cc, "US CA AU NZ PH IN PK BD EG SA CO MX MY HN SV NI "
                        "PR GU VI AS LR MM BS BZ KY ");
}

/* wxdow - day of week, 0 = Sunday, for a civil date */
static INT
wxdow(INT y, INT m, INT d)
{
    static const INT t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};

    if (m < 1 || m > 12) m = 1;             /* a bad date must not index outside t[] */
    if (m < 3) y--;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7;
}

/* wxdate - "Fri Dec 18" or "Fri 18 Dec" from "2026-12-18" */
static VOID
wxdate(const CHAR *iso, const CHAR *cc, CHAR *out, INT size, GBOOL dayname)
{
    INT y = 0, m = 0, d = 0;
    CHAR dn[8], mn[8], tmp[40];

    out[0] = '\0';
    if (wxsscanf(iso, "%d-%d-%d", &y, &m, &d) != 3 || m < 1 || m > 12) return;
    wxmsgline(WXMONTHS, m - 1, mn, sizeof(mn));
    wxmsgline(WXDAYS, wxdow(y, m, d), dn, sizeof(dn));
    if (wx12h(cc)) {
        wxfmt(tmp, sizeof(tmp), "%s%s%s %d", dayname ? dn : "", dayname ? " " : "", mn, d);
    } else {
        wxfmt(tmp, sizeof(tmp), "%s%s%d %s", dayname ? dn : "", dayname ? " " : "", d, mn);
    }
    stlcpy(out, tmp, size);
}

/* wxclock - "15:42" in the format people there use ("3:42 PM" or "15:42") */
static VOID
wxclock(const CHAR *hhmm, const CHAR *cc, CHAR *out, INT size)
{
    INT h = 0, m = 0;
    CHAR tmp[24];

    out[0] = '\0';
    if (wxsscanf(hhmm, "%d:%d", &h, &m) != 2 || h < 0 || h > 99 || m < 0 || m > 99) return;
    if (wx12h(cc)) {
        wxfmt(tmp, sizeof(tmp), "%d:%02d %s", (h % 12 == 0) ? 12 : h % 12, m, h < 12 ? "AM" : "PM");
    } else {
        wxfmt(tmp, sizeof(tmp), "%02d:%02d", h, m);
    }
    stlcpy(out, tmp, size);
}

/* wxtemp - "41\370F" or "5\370C" from degrees C */
static VOID
wxtemp(double c, GBOOL metric, CHAR *out, INT size)
{
    CHAR tmp[24];

    if (c < -99.0 || c > 99.0) c = 0.0;

    if (metric) {
        wxfmt(tmp, sizeof(tmp), "%d\370C", wxround(c));
    } else {
        wxfmt(tmp, sizeof(tmp), "%d\370F", wxround(c * 9.0 / 5.0 + 32.0));
    }
    stlcpy(out, tmp, size);
}

/* wxcompass - "NW" from degrees, using the MSG file's names */
static VOID
wxcompass(INT deg, CHAR *out, INT size)
{
    wxmsgline(WXLABELS, 4 + (((deg + 22) % 360) / 45), out, size);
}

/* wxwind - "NW 6 mph" or "NW 10 km/h"; the short form leaves out the space */
static VOID
wxwind(double kmh, INT deg, GBOOL metric, GBOOL brief, CHAR *out, INT size)
{
    CHAR dir[8], tmp[32];

    wxcompass(deg, dir, sizeof(dir));
    if (metric) {
        wxfmt(tmp, sizeof(tmp), brief ? "%s %dkm/h" : "%s %d km/h", dir, wxround(kmh));
    } else {
        wxfmt(tmp, sizeof(tmp), brief ? "%s %dmph" : "%s %d mph", dir, wxround(kmh * 0.621371));
    }
    stlcpy(out, tmp, size);
}

/* wxpress - "1020 hPa" or "30.12 in" */
static VOID
wxpress(double hpa, GBOOL metric, CHAR *out, INT size)
{
    CHAR tmp[24];

    if (hpa < 0.0 || hpa > 2000.0) hpa = 1013.0;
    if (metric) {
        wxfmt(tmp, sizeof(tmp), "%d hPa", wxround(hpa));
    } else {
        wxfmt(tmp, sizeof(tmp), "%.2f in", hpa * 0.02953);
    }
    stlcpy(out, tmp, size);
}

/* wxgroup - which of the 12 condition names a WMO code belongs to (0..11)  */
static INT
wxgroup(INT code)
{
    if (code <= 0) return 0;                        /* clear              */
    if (code == 1) return 1;                        /* mainly clear       */
    if (code == 2) return 2;                        /* partly cloudy      */
    if (code == 3) return 3;                        /* overcast           */
    if (code == 45 || code == 48) return 4;         /* fog                */
    if (code >= 51 && code <= 57) return 5;         /* drizzle            */
    if (code == 66 || code == 67) return 7;         /* freezing rain      */
    if (code >= 61 && code <= 65) return 6;         /* rain               */
    if (code >= 71 && code <= 77) return 8;         /* snow               */
    if (code >= 80 && code <= 82) return 9;         /* rain showers       */
    if (code == 85 || code == 86) return 10;        /* snow showers       */
    if (code >= 95) return 11;                      /* thunderstorm       */
    return 3;
}

/* wxtilemsg - message number of the tile for a code, day or night */
static INT
wxtilemsg(INT code, GBOOL isday)
{
    /* tile pairs in the MSG file: CLR PCL CLD FOG DRZ RAN SHW TST SNW SLT */
    static const INT typeof_group[12] = {0, 0, 1, 2, 3, 4, 5, 9, 8, 6, 8, 7};
    INT g = wxgroup(code);

    if (code < 0) return WXTBLNK;
    return WXTCLRD + typeof_group[g] * 2 + (isday ? 0 : 1);
}

/* wxtilerow - row r (0..4) of the tile for a condition */
static VOID
wxtilerow(INT code, GBOOL isday, INT r, CHAR *out, INT size)
{
    wxmsgline(wxtilemsg(code, isday), r, out, size);
}

/* wxcondname - the words for a code; short ones fit the forecast grid */
static VOID
wxcondname(INT code, GBOOL brief, CHAR *out, INT size)
{
    wxmsgline(brief ? WXCONDSH : WXCONDS, wxgroup(code), out, size);
}

/* ------------------------------------------------------------------------ */
/* cache                                                                    */
/* ------------------------------------------------------------------------ */

/* wxmaxage - cache lifetime in seconds */
static time_t
wxmaxage(VOID)
{
    return (time_t)wxcachemin * 60;
}

/* wxfind - the fresh cache entry for a key, or NULL */
static struct wxdata *
wxfind(const CHAR *key)
{
    INT i;
    time_t now = time(NULL), age = wxmaxage();

    for (i = 0; i < WXCACHESZ; i++) {
        if (wxcache[i].stamp != 0 && strcmp(wxcache[i].key, key) == 0) {
            return (now - wxcache[i].stamp <= age) ? &wxcache[i] : NULL;
        }
    }
    return NULL;
}

/* wxslot - the slot to write a key into: its own, else empty, else oldest */
static struct wxdata *
wxslot(const CHAR *key)
{
    INT i, pick = 0;

    for (i = 0; i < WXCACHESZ; i++) {
        if (wxcache[i].stamp != 0 && strcmp(wxcache[i].key, key) == 0) return &wxcache[i];
    }
    for (i = 0; i < WXCACHESZ; i++) {
        if (wxcache[i].stamp == 0) return &wxcache[i];
        if (wxcache[i].stamp < wxcache[pick].stamp) pick = i;
    }
    return &wxcache[pick];
}

/* ------------------------------------------------------------------------ */
/* where is the user                                                        */
/* ------------------------------------------------------------------------ */

/* wxbbsloc - the SysOp's fallback place */
static VOID
wxbbsloc(CHAR *out, INT size)
{
    stlcpy(out, wxbbsplace, size);
}

/* wxuserloc - the place text for a channel: account location, else the BBS */
static VOID
wxuserloc(INT chan, CHAR *out, INT size)
{
    struct usracc *acc = uacoff(chan);
    CHAR city[NADSIZ + 1], country[NADSIZ + 1];

    stlcpy(city, skpwht(acc->usrad3), sizeof(city));
    stlcpy(country, skpwht(acc->usrad4), sizeof(country));
    if (city[0] == '\0' || wxlooksip(city)) {
        wxbbsloc(out, size);
        return;
    }
    stlcpy(out, city, size);
    if (country[0] != '\0' && strchr(city, ',') == NULL) {
        stlcat(out, ", ", size);
        stlcat(out, country, size);
    }
}

/* US state codes, so "Asheville, NC" finds North Carolina */
static const CHAR *const wxstates[] = {
    "AL", "Alabama", "AK", "Alaska", "AZ", "Arizona", "AR", "Arkansas", "CA", "California",
    "CO", "Colorado", "CT", "Connecticut", "DE", "Delaware", "DC", "District of Columbia",
    "FL", "Florida", "GA", "Georgia", "HI", "Hawaii", "ID", "Idaho", "IL", "Illinois",
    "IN", "Indiana", "IA", "Iowa", "KS", "Kansas", "KY", "Kentucky", "LA", "Louisiana",
    "ME", "Maine", "MD", "Maryland", "MA", "Massachusetts", "MI", "Michigan", "MN", "Minnesota",
    "MS", "Mississippi", "MO", "Missouri", "MT", "Montana", "NE", "Nebraska", "NV", "Nevada",
    "NH", "New Hampshire", "NJ", "New Jersey", "NM", "New Mexico", "NY", "New York",
    "NC", "North Carolina", "ND", "North Dakota", "OH", "Ohio", "OK", "Oklahoma", "OR", "Oregon",
    "PA", "Pennsylvania", "RI", "Rhode Island", "SC", "South Carolina", "SD", "South Dakota",
    "TN", "Tennessee", "TX", "Texas", "UT", "Utah", "VT", "Vermont", "VA", "Virginia",
    "WA", "Washington", "WV", "West Virginia", "WI", "Wisconsin", "WY", "Wyoming", NULL
};

/* wxlow - lower-case copy */
static VOID
wxlow(CHAR *dst, INT size, const CHAR *src)
{
    INT n = 0;

    while (*src != '\0' && n < size - 1) dst[n++] = (CHAR)tolower((UCHAR)*src++);
    dst[n] = '\0';
}

/* wxsplit - "Asheville, NC": name into nm, what follows the comma into hint */
static VOID
wxsplit(const CHAR *q, CHAR *nm, INT nmsz, CHAR *hint, INT hsz)
{
    const CHAR *c = strchr(q, ',');
    INT n;

    hint[0] = '\0';
    n = c ? (INT)(c - q) : (INT)strlen(q);
    if (n > nmsz - 1) n = nmsz - 1;
    memcpy(nm, q, (size_t)n);
    nm[n] = '\0';
    while (n > 0 && nm[n - 1] == ' ') nm[--n] = '\0';
    if (c != NULL) stlcpy(hint, skpwht((CHAR *)(c + 1)), hsz);
    n = (INT)strlen(hint);
    while (n > 0 && hint[n - 1] == ' ') hint[--n] = '\0';
}

/* wxpick - which geocoder result best fits the hint text */
static cJSON *
wxpick(cJSON *results, const CHAR *hint)
{
    cJSON *r, *a, *c, *cn;
    CHAR h[48], h2[48], t[64];
    INT i;

    if (hint[0] == '\0') return cJSON_GetArrayItem(results, 0);
    wxlow(h, sizeof(h), hint);
    h2[0] = '\0';
    if (strlen(hint) == 2) {
        for (i = 0; wxstates[i] != NULL; i += 2) {
            if (sameas((CHAR *)wxstates[i], (CHAR *)hint)) wxlow(h2, sizeof(h2), wxstates[i + 1]);
        }
    }
    cJSON_ArrayForEach(r, results) {
        a = cJSON_GetObjectItem(r, "admin1");
        c = cJSON_GetObjectItem(r, "country_code");
        cn = cJSON_GetObjectItem(r, "country");
        if (a != NULL && cJSON_IsString(a)) {
            wxlow(t, sizeof(t), a->valuestring);
            if (strstr(t, h) != NULL || (h2[0] != '\0' && strcmp(t, h2) == 0)) return r;
        }
        if (c != NULL && cJSON_IsString(c)) {
            wxlow(t, sizeof(t), c->valuestring);
            if (strcmp(t, h) == 0) return r;
        }
        if (cn != NULL && cJSON_IsString(cn)) {
            wxlow(t, sizeof(t), cn->valuestring);
            if (strstr(t, h) != NULL) return r;
        }
    }
    return NULL;                            /* the hint matched nothing */
}

/* ------------------------------------------------------------------------ */
/* the network                                                              */
/* ------------------------------------------------------------------------ */

#ifdef GCDOS
/* Borland's strtoul() crashes in a Phar Lap DLL: read the hex here */
static unsigned long
hexsize(const char *p, char **stop)
{
    unsigned long n = 0;
    int d;

    while (*p == ' ' || *p == '\t') p++;
    for (;; p++) {
        if (*p >= '0' && *p <= '9') d = *p - '0';
        else if (*p >= 'a' && *p <= 'f') d = *p - 'a' + 10;
        else if (*p >= 'A' && *p <= 'F') d = *p - 'A' + 10;
        else break;
        n = (n > 0x0FFFFFFFUL) ? 0xFFFFFFFFUL : (n << 4) + d;
    }
    *stop = (char *)p;
    return n;
}
#else
#define hexsize(p, stop) strtoul(p, stop, 16)
#endif

/* wxdechunk - undo "Transfer-Encoding: chunked" in place */
static VOID
wxdechunk(struct URL *url)
{
    CHAR *src = url->response.body, *out, *o;
    size_t total;

    if (src == NULL || !sameas(url->response.transferencoding, "chunked")) return;
    total = strlen(src);
    out = (CHAR *)malloc(total + 1);
    if (out == NULL) return;
    o = out;
    for (;;) {
        CHAR *end;
        unsigned long n = hexsize(src, &end);

        if (end == src || n == 0) break;
        while (*end != '\0' && *end != '\n') end++;
        if (*end == '\n') end++;
        if ((unsigned long)strlen(end) < n) n = (unsigned long)strlen(end);
        memcpy(o, end, (size_t)n);
        o += (size_t)n;
        src = end + (size_t)n;
        while (*src == '\r' || *src == '\n') src++;
    }
    *o = '\0';
    free(url->response.body);
    url->response.body = out;
}

/* wxget - start an HTTP request for a channel */
static GBOOL
wxget(INT chan, const CHAR *address, INT stage)
{
    struct URL *url;

    if (WXU(chan)->url != NULL) return FALSE;
    url = (struct URL *)alczer(sizeof(struct URL));
    if (url == NULL) return FALSE;
    stlcpy(url->url, address, sizeof(url->url));
    url->callbk = wxhttp;
    url->usrnum = (SHORT)chan;
    WXU(chan)->url = url;
    WXU(chan)->stage = stage;
    apihttp(url);               /* may call wxhttp() before it returns */
    return TRUE;
}

/* wxgeocode - ask where a place is */
static VOID
wxgeocode(INT chan, const CHAR *text)
{
    CHAR nm[WXQLEN], hint[WXQLEN], enc[160], address[512];

    wxsplit(text, nm, sizeof(nm), hint, sizeof(hint));
    wxenc(enc, sizeof(enc), nm);
    wxfmt(address, sizeof(address),
            "http://geocoding-api.open-meteo.com/v1/search?name=%s&count=10&language=en&format=json", enc);
    stlcpy(WXU(chan)->query, text, WXQLEN);
    if (!wxget(chan, address, WXS_GEO)) WXU(chan)->stage = WXS_FAIL;
}

/* wxforecast - ask what the weather is at the geocoded place */
static VOID
wxforecast(INT chan)
{
    CHAR address[640];

    wxfmt(address, sizeof(address),
        "http://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
        "&current=temperature_2m,apparent_temperature,relative_humidity_2m,is_day,weather_code,"
        "wind_speed_10m,wind_direction_10m,pressure_msl"
        "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max,"
        "wind_speed_10m_max,wind_direction_10m_dominant,sunrise,sunset"
        "&timezone=auto&forecast_days=7",
        WXU(chan)->loc.lat, WXU(chan)->loc.lon);
    if (!wxget(chan, address, WXS_WX)) WXU(chan)->stage = WXS_FAIL;
}

/* wxnum - a number from an array slot or an object field, else def */
static double
wxnum(cJSON *item, double def)
{
    return (item != NULL && cJSON_IsNumber(item)) ? item->valuedouble : def;
}

/* wxcp437 - convert UTF-8 text to the board's CP437, in place.  Letters    */
/* CP437 has keep their glyph, other Latin letters fold to plain ASCII, and */
/* anything else becomes '?'.  The result is never longer than the source.  */
static VOID
wxcp437(CHAR *s)
{
    static const CHAR l1[] =       /* U+00C0..U+00FF */
        "AAAA\216\217\222\200E\220EEIIIID\245OOOO\231xOUUU\232YT\341"
        "\205\240\203a\204\206\221\207\212\202\210\211\215\241\214\213d\244\225\242\223o\224\366o\227\243\226\201yt\230";
    static const CHAR la[] =       /* U+0100..U+017F */
        "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiIiJjKkkLlLlLlLlLl"
        "NnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
    CHAR *w = s;
    unsigned int cp;

    while (*s != '\0') {
        UCHAR c = (UCHAR)*s++;

        if (c < 0x80) {
            *w++ = (CHAR)c;
        } else if (c >= 0xC2 && c < 0xE0 && ((UCHAR)*s & 0xC0) == 0x80) {
            cp = ((unsigned int)(c & 0x1F) << 6) | (unsigned int)((UCHAR)*s++ & 0x3F);
            if (cp >= 0xC0 && cp <= 0xFF) *w++ = l1[cp - 0xC0];
            else if (cp >= 0x100 && cp <= 0x17F) *w++ = la[cp - 0x100];
            else if (cp == 0xA3) *w++ = (CHAR)0x9C;                 /* pound */
            else *w++ = '?';
        } else {
            *w++ = '?';                                             /* anything longer */
            while (((UCHAR)*s & 0xC0) == 0x80) s++;
        }
    }
    *w = '\0';
}

/* wxstr - copy a string value, else empty */
static VOID
wxstr(cJSON *item, CHAR *out, INT size)
{
    stlcpy(out, (item != NULL && cJSON_IsString(item)) ? item->valuestring : "", size);
    wxcp437(out);
}

/* wxclip - the part of "2026-12-18T07:23" after the T */
static VOID
wxclip(cJSON *item, CHAR *out, INT size)
{
    CHAR tmp[24];
    const CHAR *t;

    wxstr(item, tmp, sizeof(tmp));
    t = strchr(tmp, 'T');
    stlcpy(out, t != NULL ? t + 1 : "", size);
}

/* wxfillloc - turn one geocoder result into a place; FALSE if it is unusable */
static GBOOL
wxfillloc(struct wxloc *loc, cJSON *r)
{
    CHAR tmp[48], reg[24], cn[4];

    setmem((CHAR *)loc, sizeof(*loc), 0);
    loc->lat = wxnum(cJSON_GetObjectItem(r, "latitude"), 0.0);
    loc->lon = wxnum(cJSON_GetObjectItem(r, "longitude"), 0.0);
    if (loc->lat < -90.0 || loc->lat > 90.0 || loc->lon < -180.0 || loc->lon > 180.0) return FALSE;
    wxstr(cJSON_GetObjectItem(r, "country_code"), loc->cc, sizeof(loc->cc));
    wxstr(cJSON_GetObjectItem(r, "name"), tmp, sizeof(tmp));
    wxstr(cJSON_GetObjectItem(r, "admin1"), reg, sizeof(reg));
    wxstr(cJSON_GetObjectItem(r, "country_code"), cn, sizeof(cn));
    if (reg[0] != '\0' && strlen(tmp) + strlen(reg) + 2 < sizeof(loc->name)) {
        stlcat(tmp, ", ", sizeof(tmp));
        stlcat(tmp, reg, sizeof(tmp));
    }
    if (cn[0] != '\0' && strlen(tmp) + 4 < sizeof(loc->name)) {
        stlcat(tmp, ", ", sizeof(tmp));
        stlcat(tmp, cn, sizeof(tmp));
    }
    stlcpy(loc->name, tmp, sizeof(loc->name));
    return TRUE;
}

/* wxisplace - TRUE for towns, cities, regions and countries (not peaks or airports) */
static GBOOL
wxisplace(cJSON *r)
{
    cJSON *f = cJSON_GetObjectItem(r, "feature_code");

    if (f == NULL || !cJSON_IsString(f)) return TRUE;
    return (strncmp(f->valuestring, "PPL", 3) == 0 || strncmp(f->valuestring, "PCL", 3) == 0 ||
            strncmp(f->valuestring, "ADM", 3) == 0) ? TRUE : FALSE;
}

/* wxgeodone - a geocode answer arrived.  Returns 0 if nothing was found,   */
/* 1 if one place was settled on (in u->loc), 2 if several places fit and   */
/* the user must choose (in u->cand).  Places taken from the account field  */
/* never ask: they get the best match.                                      */
static INT
wxgeodone(INT chan, cJSON *root)
{
    struct wxusr *u = WXU(chan);
    cJSON *results = cJSON_GetObjectItem(root, "results"), *r;
    CHAR nm[WXQLEN], hint[WXQLEN], want[WXQLEN];
    double pop[WXMAXC];
    INT pass, nexact = 0, n = 0, k;

    u->ncand = 0;
    if (results == NULL || !cJSON_IsArray(results) || cJSON_GetArraySize(results) == 0) return 0;
    wxsplit(u->query, nm, sizeof(nm), hint, sizeof(hint));
    if (hint[0] != '\0') {                  /* "city, state/country": the hint decides */
        r = wxpick(results, hint);
        if (r != NULL) return wxfillloc(&u->loc, r) ? 1 : 0;
    }
    if (u->autoq) {
        r = cJSON_GetArrayItem(results, 0);
        return wxfillloc(&u->loc, r) ? 1 : 0;
    }
    wxlow(want, sizeof(want), nm);
    for (pass = 0; pass < 2; pass++) {        /* pass 0: exact name matches, pass 1: the rest */
        cJSON_ArrayForEach(r, results) {
            struct wxloc loc;
            CHAR have[WXQLEN];
            GBOOL exact;

            if (n >= WXMAXC) break;
            if (!wxisplace(r) || !wxfillloc(&loc, r)) continue;
            wxstr(cJSON_GetObjectItem(r, "name"), have, sizeof(have));
            wxlow(have, sizeof(have), have);
            exact = (strcmp(have, want) == 0) ? TRUE : FALSE;
            if (exact != (pass == 0 ? TRUE : FALSE)) continue;
            for (k = 0; k < n; k++) if (strcmp(u->cand[k].name, loc.name) == 0) break;
            if (k < n) continue;              /* same label already listed */
            u->cand[n] = loc;
            pop[n] = wxnum(cJSON_GetObjectItem(r, "population"), 0.0);
            n++;
            if (pass == 0) nexact++;
        }
    }
    if (n == 0) {                             /* only peaks and the like: take the first */
        r = cJSON_GetArrayItem(results, 0);
        return wxfillloc(&u->loc, r) ? 1 : 0;
    }
    if (n == 1 || nexact == 1 ||
        (nexact > 1 && pop[0] >= 100000.0 && pop[0] >= 5.0 * pop[1])) {
        u->loc = u->cand[0];                  /* one clear answer */
        return 1;
    }
    u->ncand = n;
    return 2;
}

/* wxwxdone - a forecast arrived: file it in the cache; TRUE if it was good */
static GBOOL
wxwxdone(INT chan, cJSON *root)
{
    struct wxusr *u = WXU(chan);
    struct wxdata *d;
    cJSON *cur = cJSON_GetObjectItem(root, "current");
    cJSON *day = cJSON_GetObjectItem(root, "daily");
    cJSON *t, *c2, *hi, *lo, *pp, *wc, *ws, *wd, *sr, *ss;
    INT i, n;
    CHAR key[WXQLEN];

    if (cur == NULL || day == NULL) return FALSE;
    wxkey(key, sizeof(key), u->key);
    d = wxslot(key);
    setmem((CHAR *)d, sizeof(*d), 0);
    stlcpy(d->key, key, sizeof(d->key));
    d->loc = u->loc;
    d->fallback = (u->tryn > 0);
    wxstr(cJSON_GetObjectItem(cur, "time"), d->now.when, sizeof(d->now.when));
    d->now.temp = wxnum(cJSON_GetObjectItem(cur, "temperature_2m"), 0.0);
    d->now.feels = wxnum(cJSON_GetObjectItem(cur, "apparent_temperature"), d->now.temp);
    d->now.hum = wxround(wxnum(cJSON_GetObjectItem(cur, "relative_humidity_2m"), 0.0));
    d->now.isday = wxround(wxnum(cJSON_GetObjectItem(cur, "is_day"), 1.0));
    d->now.code = wxround(wxnum(cJSON_GetObjectItem(cur, "weather_code"), 0.0));
    d->now.wind = wxnum(cJSON_GetObjectItem(cur, "wind_speed_10m"), 0.0);
    d->now.wdir = wxround(wxnum(cJSON_GetObjectItem(cur, "wind_direction_10m"), 0.0));
    d->now.press = wxnum(cJSON_GetObjectItem(cur, "pressure_msl"), 1013.0);
    t = cJSON_GetObjectItem(day, "time");
    c2 = cJSON_GetObjectItem(day, "weather_code");
    hi = cJSON_GetObjectItem(day, "temperature_2m_max");
    lo = cJSON_GetObjectItem(day, "temperature_2m_min");
    pp = cJSON_GetObjectItem(day, "precipitation_probability_max");
    ws = cJSON_GetObjectItem(day, "wind_speed_10m_max");
    wd = cJSON_GetObjectItem(day, "wind_direction_10m_dominant");
    wc = c2;
    sr = cJSON_GetObjectItem(day, "sunrise");
    ss = cJSON_GetObjectItem(day, "sunset");
    n = (t != NULL && cJSON_IsArray(t)) ? cJSON_GetArraySize(t) : 0;
    if (n > WXNDAYS) n = WXNDAYS;
    if (n == 0) {
        d->stamp = 0;
        return FALSE;
    }
    for (i = 0; i < n; i++) {
        wxstr(cJSON_GetArrayItem(t, i), d->day[i].date, sizeof(d->day[i].date));
        d->day[i].code = wxround(wxnum(cJSON_GetArrayItem(wc, i), 0.0));
        d->day[i].hi = wxnum(cJSON_GetArrayItem(hi, i), 0.0);
        d->day[i].lo = wxnum(cJSON_GetArrayItem(lo, i), 0.0);
        d->day[i].pop = wxround(wxnum(cJSON_GetArrayItem(pp, i), 0.0));
        d->day[i].wind = wxnum(cJSON_GetArrayItem(ws, i), 0.0);
        d->day[i].wdir = wxround(wxnum(cJSON_GetArrayItem(wd, i), 0.0));
        wxclip(cJSON_GetArrayItem(sr, i), d->day[i].rise, sizeof(d->day[i].rise));
        wxclip(cJSON_GetArrayItem(ss, i), d->day[i].set, sizeof(d->day[i].set));
    }
    d->ndays = n;
    d->stamp = time(NULL);
    return TRUE;
}

#ifdef GCDOS
/* wxjalloc - cJSON allocator: the engine heap, objects under 64K */
static VOID *
wxjalloc(size_t n)
{
    return(galmalloc((UINT)n));
}

static VOID
wxjfree(VOID *p)
{
    galfree(p);
}
#endif

/* wxhttp - HTTP client callback; only records what happened (see top) */
VOID
wxhttp(struct URL *url)
{
    INT chan = url->usrnum;
    struct wxusr *u = WXU(chan);
    INT stage = u->stage;
    cJSON *root;
    GBOOL ok = FALSE;

    u->url = NULL;
    if (url->error == HTTPERRABORT) {                   /* hung up: abandon */
        u->stage = WXS_IDLE;
        u->want = WXW_NONE;
    } else if (url->error == 0 && url->response.statuscode == 200 && strhascontent(url->response.body)) {
        wxdechunk(url);
        root = cJSON_Parse(url->response.body);
        if (root != NULL) {
            if (stage == WXS_GEO) {
                INT found = wxgeodone(chan, root);

                if (found == 1) {
                    u->stage = WXS_NEEDWX;
                } else if (found == 2) {
                    u->stage = WXS_PICK;
                } else {
                    u->stage = (u->tryn == 0 && u->autoq) ? WXS_NEEDBB : WXS_NOTFND;
                }
                ok = TRUE;
            } else if (stage == WXS_WX) {
                if (wxwxdone(chan, root)) {
                    u->stage = WXS_SHOW;
                    ok = TRUE;
                }
            }
            cJSON_Delete(root);
        }
    }
    if (!ok && u->stage != WXS_IDLE) {
        shocst("ELWWX HTTP", "%s", spr("chan %d stage %d err %d status %d", chan, stage, url->error, url->response.statuscode));
        u->stage = WXS_FAIL;
    }
    if (url->response.body != NULL) {
        free(url->response.body);
        url->response.body = NULL;
    }
    free(url);
}

/* wxstart - begin a lookup for a channel (does nothing if one is running) */
static VOID
wxstart(INT chan, const CHAR *text, INT want, GBOOL autoq)
{
    struct wxusr *u = WXU(chan);
    struct wxdata *d;
    CHAR key[WXQLEN];

    if (u->stage != WXS_IDLE || u->url != NULL) return;
    wxkey(key, sizeof(key), text);
    stlcpy(u->key, key, sizeof(u->key));
    stlcpy(u->query, text, sizeof(u->query));
    u->want = want;
    u->autoq = autoq;
    u->tryn = 0;
    d = wxfind(key);
    if (d != NULL) {
        u->stage = WXS_SHOW;
        return;
    }
    wxgeocode(chan, text);
}

/* wxask_or_defer - start a lookup now, or park it until the channel is idle */
static VOID
wxrequest(INT chan, const CHAR *text, INT want, GBOOL autoq)
{
    struct wxusr *u = WXU(chan);

    if (u->stage == WXS_IDLE && u->url == NULL) {
        wxstart(chan, text, want, autoq);
        return;
    }
    u->dwant = want;
    u->dauto = autoq;
    stlcpy(u->dtext, text, sizeof(u->dtext));
}

/* ------------------------------------------------------------------------ */
/* output                                                                   */
/* ------------------------------------------------------------------------ */

/* wxcur - the cached data for what a channel is looking at, or NULL.        */
/* With nothing chosen it follows the account's own location, and quietly    */
/* starts a lookup so the next call has data.                                */
static struct wxdata *
wxcur(INT chan)
{
    struct wxusr *u = WXU(chan);
    struct wxdata *d;
    CHAR text[WXQLEN];

    if (u->key[0] == '\0') {
        wxuserloc(chan, text, sizeof(text));
        wxkey(u->key, sizeof(u->key), text);
    }
    d = wxfind(u->key);
    if (d == NULL && u->stage == WXS_IDLE && time(NULL) >= u->nextauto) {
        wxuserloc(chan, text, sizeof(text));
        wxstart(chan, text, WXW_NONE, TRUE);
    }
    return d;
}

/* wxshownow - the current conditions screen */
static VOID
wxshownow(INT chan)
{
    setmbk(wxmsg);
    prfmsg(WXNOW);
    if (usroff(chan)->state == wxstt) prfmsg(wxsysop() ? WXMPROMS : WXMPROM);   /* /weather from elsewhere: no module prompt */
    rstmbk();
    outprf(chan);
}

/* wxcell - append text centred in a 10 column cell, in a colour */
static VOID
wxcell(CHAR *row, INT size, const CHAR *colour, const CHAR *text)
{
    CHAR cell[16];
    INT len = (INT)strlen(text), lead, i;

    if (len > 10) len = 10;
    lead = (10 - len) / 2;
    for (i = 0; i < 10; i++) cell[i] = ' ';
    memcpy(cell + lead, text, (size_t)len);
    cell[10] = '\0';
    stlcat(row, colour, size);
    stlcat(row, cell, size);
}

/* wxshowfcst - the 7 day forecast, 80 columns by 20 rows */
static VOID
wxshowfcst(INT chan, struct wxdata *d)
{
    GBOOL metric = wxmetric(chan, d->loc.cc);
    CHAR row[WXROWSZ], text[48], lbl[3][12];
    INT i, r, n = d->ndays, rowno;
    const CHAR *edge = "\033[0;1;34m\272";          /* blue, CP437 double bar */

    wxmsgline(WXLABELS, 0, lbl[0], sizeof(lbl[0]));
    wxmsgline(WXLABELS, 1, lbl[1], sizeof(lbl[1]));
    wxmsgline(WXLABELS, 2, lbl[2], sizeof(lbl[2]));
    btuxnf(chan, 0, 19);                            /* no pager over the grid */
    setmbk(wxmsg);
    prfmsg(WXFHDR);
    rstmbk();

    /* day name row, date row */
    for (rowno = 0; rowno < 2; rowno++) {
        stlcpy(row, edge, sizeof(row));
        for (i = 0; i < n; i++) {
            if (i > 0) stlcat(row, "\033[0m ", sizeof(row));
            if (rowno == 0) {
                CHAR dn[8];
                INT y = 0, m = 0, dd = 0;

                wxsscanf(d->day[i].date, "%d-%d-%d", &y, &m, &dd);
                wxmsgline(WXDAYS, wxdow(y, m, dd), dn, sizeof(dn));
                wxcell(row, sizeof(row), i == 0 ? "\033[1;33m" : "\033[1;37m", dn);
            } else {
                wxdate(d->day[i].date, d->loc.cc, text, sizeof(text), FALSE);
                wxcell(row, sizeof(row), "\033[0;37m", text);
            }
        }
        stlcat(row, "\033[0;1;34m\272", sizeof(row));
        prf("%s\n", row);
    }

    /* tiles: each tile is 9 columns, then one blank column to make 10 */
    for (r = 0; r < WXTILEH; r++) {
        stlcpy(row, edge, sizeof(row));
        for (i = 0; i < n; i++) {
            CHAR tile[160];

            if (i > 0) stlcat(row, " ", sizeof(row));
            wxtilerow(d->day[i].code, TRUE, r, tile, sizeof(tile));
            stlcat(row, tile, sizeof(row));
            stlcat(row, " ", sizeof(row));
        }
        stlcat(row, "\033[0;1;34m\272", sizeof(row));
        prf("%s\n", row);
    }

    /* condition, hi, lo, rain, wind */
    for (rowno = 0; rowno < 5; rowno++) {
        stlcpy(row, edge, sizeof(row));
        for (i = 0; i < n; i++) {
            CHAR tmp[64];
            const CHAR *col = "\033[0;37m";

            if (i > 0) stlcat(row, "\033[0m ", sizeof(row));
            switch (rowno) {
            case 0:
                wxcondname(d->day[i].code, TRUE, tmp, sizeof(tmp));
                col = "\033[1;37m";
                break;
            case 1:
                wxtemp(d->day[i].hi, metric, text, sizeof(text));
                wxfmt(tmp, sizeof(tmp), "%s %s", lbl[0], text);
                col = "\033[1;31m";
                break;
            case 2:
                wxtemp(d->day[i].lo, metric, text, sizeof(text));
                wxfmt(tmp, sizeof(tmp), "%s %s", lbl[1], text);
                col = "\033[1;36m";
                break;
            case 3:
                wxfmt(tmp, sizeof(tmp), "%s %d%%", lbl[2], d->day[i].pop);
                col = "\033[0;36m";
                break;
            default:
                wxwind(d->day[i].wind, d->day[i].wdir, metric, TRUE, tmp, sizeof(tmp));
                break;
            }
            wxcell(row, sizeof(row), col, tmp);
        }
        stlcat(row, "\033[0;1;34m\272", sizeof(row));
        prf("%s\n", row);
    }
    setmbk(wxmsg);
    prfmsg(WXFSEP);
    prfmsg(WXFFTR);
    prfmsg(WXPAUSE);
    rstmbk();
    outprf(chan);
}

/* wxdeliver - the pump found data for a channel: show what it asked for */
static VOID
wxdeliver(INT chan)
{
    struct wxusr *u = WXU(chan);
    struct wxdata *d = wxfind(u->key);
    INT want = u->want;

    u->stage = WXS_IDLE;
    u->want = WXW_NONE;
    if (want == WXW_NONE || d == NULL) return;
    if (want == WXW_FCST) {
        if (u->global) prf("\n");                 /* the prompt was redrawn after the lookup note: start the grid on a fresh line */
        wxshowfcst(chan, d);
        if (u->global) {
            u->gpause = TRUE;
        } else {
            usroff(chan)->substt = WXM_PAUSE;
        }
    } else {
        wxshownow(chan);
        if (!u->global) usroff(chan)->substt = WXM_MENU;
    }
    u->global = FALSE;
}

/* wxpicklist - several places fit: show them and wait for a number */
static VOID
wxpicklist(INT chan)
{
    struct wxusr *u = WXU(chan);
    INT k;

    setmbk(wxmsg);
    prfmsg(WXPKHDR, u->query);
    for (k = 0; k < u->ncand; k++) prf("  %d. %s\n", k + 1, u->cand[k].name);
    prfmsg(WXPKFTR, u->ncand);
    rstmbk();
    outprf(chan);
    u->pwant = u->want;
    u->pglobal = u->global;
    u->want = WXW_NONE;
    u->global = FALSE;
    u->stage = WXS_IDLE;
    if (u->pglobal) u->gpick = TRUE; else usroff(chan)->substt = WXM_PICK;
}

/* wxchoose - the current user picked place k (counting from 0) from the list */
static VOID
wxchoose(INT k)
{
    struct wxusr *u = WXU(usrnum);
    CHAR text[WXQLEN];

    u->loc = u->cand[k];
    wxfmt(text, sizeof(text), "@%.3f,%.3f", u->loc.lat, u->loc.lon);
    wxkey(u->key, sizeof(u->key), text);    /* keyed by position, so nobody else's "hell" is ours */
    u->want = u->pwant;
    u->global = u->pglobal;
    u->autoq = FALSE;
    u->tryn = 0;
    u->ncand = 0;
    u->gpick = FALSE;
    u->stage = (wxfind(u->key) != NULL) ? WXS_SHOW : WXS_NEEDWX;
    setmbk(wxmsg);
    prfmsg(WXLOOK, u->loc.name);
    rstmbk();
}

/* wxpump - every few seconds: second requests, deliveries, failures */
VOID
wxpump(VOID)
{
    INT i, saved;
    struct wxusr *u;

    for (i = 0; i < nterms; i++) {
        u = WXU(i);
        if (u->stage == WXS_IDLE && u->dwant != WXW_NONE && usroff(i)->usrcls == ACTUSR) {
            saved = usrnum;
            curusr(i);
            wxstart(i, u->dtext, u->dwant, u->dauto);
            u->dwant = WXW_NONE;
            curusr(saved);
            continue;
        }
        if (u->stage < WXS_NEEDWX) continue;
        if (usroff(i)->usrcls != ACTUSR) {          /* gone before the answer */
            u->stage = WXS_IDLE;
            u->want = WXW_NONE;
            u->dwant = WXW_NONE;
            continue;
        }
        saved = usrnum;
        curusr(i);
        switch (u->stage) {
        case WXS_NEEDWX:
            wxforecast(i);
            break;
        case WXS_NEEDBB: {
            CHAR bb[WXQLEN];

            u->tryn = 1;
            wxbbsloc(bb, sizeof(bb));
            wxgeocode(i, bb);
            break;
        }
        case WXS_SHOW:
            wxdeliver(i);
            break;
        case WXS_PICK:
            wxpicklist(i);
            break;
        case WXS_NOTFND:
        case WXS_FAIL:
            u->nextauto = time(NULL) + WXFAILSEC;
            if (u->want != WXW_NONE) {
                setmbk(wxmsg);
                if (u->stage == WXS_NOTFND) prfmsg(WXNOFND, u->query); else prfmsg(WXFAIL);
                rstmbk();
                outprf(i);
                if (usroff(i)->state == wxstt) {
                    usroff(i)->substt = WXM_MENU;
                    setmbk(wxmsg);
                    prfmsg(wxsysop() ? WXMPROMS : WXMPROM);  /* back to our prompt */
                    rstmbk();
                    outprf(i);
                }
            }
            u->stage = WXS_IDLE;
            u->want = WXW_NONE;
            u->global = FALSE;
            break;
        default:
            break;
        }
        curusr(saved);
    }
    rtkick(WXPUMPSEC, wxpump);
}

/* ------------------------------------------------------------------------ */
/* text variables                                                           */
/* ------------------------------------------------------------------------ */

#define TV_CITY    0
#define TV_COND    1
#define TV_TEMP    2
#define TV_FEELS   3
#define TV_HUM     4
#define TV_WIND    5
#define TV_PRESS   6
#define TV_HI      7
#define TV_LO      8
#define TV_POP     9
#define TV_RISE    10
#define TV_SET     11
#define TV_TIME    12
#define TV_DATE    13
#define TV_UNITS   14
#define TV_VER     15
#define TV_ICON1   16                       /* ICON1..ICON5 follow */

/* wxtvfill - the value of a text variable for the current user */
static VOID
wxtvfill(INT id, CHAR *out, INT size)
{
    struct wxdata *d;
    GBOOL metric;
    CHAR tmp[64];

    out[0] = '\0';
    if (id == TV_VER) {
        stlcpy(out, WXVERSION, size);
        return;
    }
    if (usrnum < 0 || usrnum >= nterms) return;    /* no user online: nothing to fill */
    d = wxcur(usrnum);
    if (d == NULL) {
        if (id >= TV_ICON1) {                       /* blank tile rows       */
            wxtilerow(-1, TRUE, id - TV_ICON1, out, size);
        } else {
            stlcpy(out, "--", size);
        }
        return;
    }
    metric = wxmetric(usrnum, d->loc.cc);
    switch (id) {
    case TV_CITY:
        stlcpy(out, d->loc.name, size);
        break;
    case TV_COND:
        wxcondname(d->now.code, FALSE, out, size);
        break;
    case TV_TEMP:
        wxtemp(d->now.temp, metric, out, size);
        break;
    case TV_FEELS:
        wxtemp(d->now.feels, metric, out, size);
        break;
    case TV_HUM:
        wxfmt(tmp, sizeof(tmp), "%d%%", d->now.hum);
        stlcpy(out, tmp, size);
        break;
    case TV_WIND:
        wxwind(d->now.wind, d->now.wdir, metric, FALSE, out, size);
        break;
    case TV_PRESS:
        wxpress(d->now.press, metric, out, size);
        break;
    case TV_HI:
        wxtemp(d->day[0].hi, metric, out, size);
        break;
    case TV_LO:
        wxtemp(d->day[0].lo, metric, out, size);
        break;
    case TV_POP:
        wxfmt(tmp, sizeof(tmp), "%d%%", d->day[0].pop);
        stlcpy(out, tmp, size);
        break;
    case TV_RISE:
        wxclock(d->day[0].rise, d->loc.cc, out, size);
        break;
    case TV_SET:
        wxclock(d->day[0].set, d->loc.cc, out, size);
        break;
    case TV_TIME: {
        const CHAR *t = strchr(d->now.when, 'T');

        wxclock(t != NULL ? t + 1 : "", d->loc.cc, out, size);
        break;
    }
    case TV_DATE: {
        CHAR day[11];

        stlcpy(day, d->now.when, sizeof(day));
        wxdate(day, d->loc.cc, out, size, TRUE);
        break;
    }
    case TV_UNITS:
        stlcpy(out, metric ? "Celsius" : "Fahrenheit", size);
        break;
    default:
        if (id >= TV_ICON1 && id < TV_ICON1 + WXTILEH) {
            wxtilerow(d->now.code, d->now.isday != 0, id - TV_ICON1, out, size);
        }
        break;
    }
}

#define WXTV(fn, id, sz) static CHAR *fn(VOID) { static CHAR b[sz]; wxtvfill(id, b, sizeof(b)); return b; }
WXTV(tvcity, TV_CITY, WXTVSZ)
WXTV(tvcond, TV_COND, WXTVSZ)
WXTV(tvtemp, TV_TEMP, WXTVSZ)
WXTV(tvfeels, TV_FEELS, WXTVSZ)
WXTV(tvhum, TV_HUM, WXTVSZ)
WXTV(tvwind, TV_WIND, WXTVSZ)
WXTV(tvpress, TV_PRESS, WXTVSZ)
WXTV(tvhi, TV_HI, WXTVSZ)
WXTV(tvlo, TV_LO, WXTVSZ)
WXTV(tvpop, TV_POP, WXTVSZ)
WXTV(tvrise, TV_RISE, WXTVSZ)
WXTV(tvset, TV_SET, WXTVSZ)
WXTV(tvtime, TV_TIME, WXTVSZ)
WXTV(tvdate, TV_DATE, WXTVSZ)
WXTV(tvunits, TV_UNITS, WXTVSZ)
WXTV(tvver, TV_VER, WXTVSZ)
WXTV(tvicon1, TV_ICON1, 160)
WXTV(tvicon2, TV_ICON1 + 1, 160)
WXTV(tvicon3, TV_ICON1 + 2, 160)
WXTV(tvicon4, TV_ICON1 + 3, 160)
WXTV(tvicon5, TV_ICON1 + 4, 160)

/* ------------------------------------------------------------------------ */
/* module                                                                   */
/* ------------------------------------------------------------------------ */

/* init__elwwx - the module's one entry point */
VOID EXPORT
init__elwwx(VOID)
{
    INT i;

    stzcpy(wxmod.descrp, gmdnam("ELWWX.MDF"), MNMSIZ);
    wxstt = register_module(&wxmod);
    wxmsg = opnmsg("elwwx.mcv");
    setmem((CHAR *)wxcache, sizeof(wxcache), 0);
    setmem((CHAR *)wxtxt, sizeof(wxtxt), 0);
    setmbk(wxmsg);
    for (i = WXDAYS; i <= WXTBLNK; i++) {
        CHAR *t = getmsg(i);

        wxtxt[i] = (CHAR *)alczer((INT)strlen(t) + 1);
        if (wxtxt[i] != NULL) stlcpy(wxtxt[i], t, (INT)strlen(t) + 1);
    }
    wxmsgcache = numopt(WXCACHE, 1, 120);
    stlcpy(wxmsgunits, stgopt(WXUNITS), sizeof(wxmsgunits));
    stlcpy(wxmsgplace, stgopt(WXBBSLOC), sizeof(wxmsgplace));
    rstmbk();
    wxcfgload();
    wxapply();
#ifdef GCDOS
    {
        cJSON_Hooks hooks;

        hooks.malloc_fn = wxjalloc;
        hooks.free_fn = wxjfree;
        cJSON_InitHooks(&hooks);
    }
#endif
    wxublk = alcblok((USHORT)nterms, (USHORT)sizeof(struct wxusr));
    for (i = 0; i < nterms; i++) setmem((CHAR *)WXU(i), sizeof(struct wxusr), 0);

    register_textvar("WX_CITY", tvcity);
    register_textvar("WX_COND", tvcond);
    register_textvar("WX_TEMP", tvtemp);
    register_textvar("WX_FEELS", tvfeels);
    register_textvar("WX_HUM", tvhum);
    register_textvar("WX_WIND", tvwind);
    register_textvar("WX_PRESS", tvpress);
    register_textvar("WX_HI", tvhi);
    register_textvar("WX_LO", tvlo);
    register_textvar("WX_POP", tvpop);
    register_textvar("WX_SUNRISE", tvrise);
    register_textvar("WX_SUNSET", tvset);
    register_textvar("WX_TIME", tvtime);
    register_textvar("WX_DATE", tvdate);
    register_textvar("WX_UNITS", tvunits);
    register_textvar("WX_VER", tvver);
    register_textvar("WX_ICON1", tvicon1);
    register_textvar("WX_ICON2", tvicon2);
    register_textvar("WX_ICON3", tvicon3);
    register_textvar("WX_ICON4", tvicon4);
    register_textvar("WX_ICON5", tvicon5);

    globalcmd(wxglobal);
    rtkick(WXPUMPSEC, wxpump);
    shocst("ELWWX", "%s", "Weather v" WXVERSION " (open-meteo.com), (C) 2026 Elwynor Technologies");
}

/* wxreset - forget what a channel was doing (never touches a request in flight) */
static VOID
wxreset(INT chan)
{
    struct wxusr *u = WXU(chan);

    if (u->url == NULL) {
        u->stage = WXS_IDLE;
        u->want = WXW_NONE;
        setmem((CHAR *)&u->loc, sizeof(u->loc), 0);
    }
    u->ncand = 0;
    u->gpick = FALSE;
    u->units = WXU_AUTO;
    u->moved = FALSE;
    u->global = FALSE;
    u->gpause = FALSE;
    u->dwant = WXW_NONE;
    u->key[0] = '\0';
    u->query[0] = '\0';
    u->nextauto = 0;
}

/* wxlogon - logon supplemental: start looking up their weather in the background */
GBOOL
wxlogon(VOID)
{
    CHAR text[WXQLEN];

    wxreset(usrnum);
    wxuserloc(usrnum, text, sizeof(text));
    wxkey(WXU(usrnum)->key, sizeof(WXU(usrnum)->key), text);
    wxstart(usrnum, text, WXW_NONE, TRUE);
    return FALSE;
}

/* wxlogoff - logoff supplemental */
GBOOL
wxlogoff(VOID)
{
    wxreset(usrnum);
    return FALSE;
}

/* wxhangup - hangup routine */
VOID
wxhangup(VOID)
{
    wxreset(usrnum);
}

/* wxshutdown - finish-up routine */
VOID
wxshutdown(VOID)
{
    if (wxcfgf != NULL) dfaClose(wxcfgf);
    clsmsg(wxmsg);
}

/* ------------------------------------------------------------------------ */
/* online settings                                                          */
/* ------------------------------------------------------------------------ */

/* wxapply - the values in force: an online setting, else the MSG file's */
static VOID
wxapply(VOID)
{
    wxcachemin = (wxcfg.cachemin >= 1 && wxcfg.cachemin <= 120) ? wxcfg.cachemin : wxmsgcache;
    stlcpy(wxunitopt, wxcfg.units[0] != '\0' ? wxcfg.units : wxmsgunits, sizeof(wxunitopt));
    stlcpy(wxbbsplace, wxcfg.bbsloc[0] != '\0' ? wxcfg.bbsloc : wxmsgplace, sizeof(wxbbsplace));
}

/* wxexists - can this file be opened */
static GBOOL
wxexists(const CHAR *name)
{
    FILE *fp = fopen(name, FOPRB);

    if (fp == NULL) return FALSE;
    fclose(fp);
    return TRUE;
}

/* wxcfgload - open the settings file and read the record, if there is one */
static VOID
wxcfgload(VOID)
{
    setmem((CHAR *)&wxcfg, sizeof(wxcfg), 0);
    wxcfgf = NULL;
#ifndef GCDOS                       /* WG2 has no dfaVirgin(): ship the .DAT */
    if (!wxexists("ELWWXCF.DAT") && wxexists("ELWWXCF.VIR")) {
        dfaVirgin("ELWWXCF", NULL);
    }
#endif
    if (!wxexists("ELWWXCF.DAT")) {
        shocst("ELWWX", "%s", "ELWWXCF.DAT missing: settings come from ELWWX.MSG");
        return;
    }
    wxcfgf = dfaOpen("ELWWXCF.DAT", sizeof(struct wxset), NULL);
    dfaSetBlk(wxcfgf);
    if (!dfaAcqLO(&wxcfg, 0) || wxcfg.version != WXSETVER) {
        setmem((CHAR *)&wxcfg, sizeof(wxcfg), 0);
    }
    wxcfg.units[sizeof(wxcfg.units) - 1] = '\0';
    wxcfg.bbsloc[sizeof(wxcfg.bbsloc) - 1] = '\0';
    dfaRstBlk();
}

/* wxcfgsave - write the record, apply it, and note who did it */
static VOID
wxcfgsave(const CHAR *what)
{
    struct wxset old;
    CHAR note[120];
    INT i;

    stlcpy(wxcfg.key, WXSETKEY, sizeof(wxcfg.key));
    wxcfg.version = WXSETVER;
    stlcpy(wxcfg.editor, uacoff(usrnum)->userid, sizeof(wxcfg.editor));
    dfaSetBlk(wxcfgf);
    if (dfaAcqLO(&old, 0)) {
        dfaUpdateDup(&wxcfg);
    } else {
        dfaInsertDup(&wxcfg);
    }
    dfaRstBlk();
    wxapply();
    /* a changed BBS place or unit choice must not leave old fallbacks behind */
    for (i = 0; i < WXCACHESZ; i++) {
        if (wxcache[i].fallback) wxcache[i].stamp = 0;
    }
    wxfmt(note, sizeof(note), "%.29s: %.80s", wxcfg.editor, what);
    shocst("ELWWX SETTINGS", "%s", note);
}

/* wxsysop - may this user change the settings */
static GBOOL
wxsysop(VOID)
{
    CHAR sysop[] = "SYSOP";
    CHAR master[] = "MASTER";

    return haskey(sysop) == 1 || haskey(master) == 1;
}

/* wxprompt - the module menu prompt, with the SysOp's extra choice */
static VOID
wxprompt(VOID)
{
    setmbk(wxmsg);
    prfmsg(wxsysop() ? WXMPROMS : WXMPROM);
    rstmbk();
}

/* wxsetmenu - the settings screen */
static VOID
wxsetmenu(VOID)
{
    CHAR mins[8];

    wxfmt(mins, sizeof(mins), "%d", wxcachemin);
    setmbk(wxmsg);
    prfmsg(WXSETS,
           wxbbsplace, wxcfg.bbsloc[0] != '\0' ? "(set online)" : "(from ELWWX.MSG)",
           mins, wxcfg.cachemin != 0 ? "(set online)" : "(from ELWWX.MSG)",
           wxunitopt, wxcfg.units[0] != '\0' ? "(set online)" : "(from ELWWX.MSG)");
    rstmbk();
    usrptr->substt = WXM_SET;
}

/* wxsetask - ask for the new value of setting n */
static VOID
wxsetask(INT n)
{
    CHAR mins[8];

    WXU(usrnum)->setno = n;
    wxfmt(mins, sizeof(mins), "%d", wxcachemin);
    setmbk(wxmsg);
    if (n == 1) {
        prfmsg(WXSETVAL, "BBS location", wxbbsplace, "city, city/state, country or postal code");
    } else if (n == 2) {
        prfmsg(WXSETVAL, "Cache minutes", mins, "1 to 120");
    } else {
        prfmsg(WXSETVAL, "Units", wxunitopt, "AUTO, METRIC or IMPERIAL");
    }
    rstmbk();
    usrptr->substt = WXM_SETV;
}

/* wxsetval - take the new value: ENTER keeps, "-" goes back to the MSG file */
static VOID
wxsetval(VOID)
{
    CHAR text[WXQLEN];
    CHAR what[96];
    const CHAR *bad = NULL;
    INT n = WXU(usrnum)->setno;
    INT m;
    GBOOL reset;

    rstrin();
    stlcpy(text, skpwht(input), sizeof(text));
    unpad(text);
    reset = (strcmp(text, "-") == 0);
    if (text[0] == '\0') {
        wxsetmenu();
        return;
    }
    if (n == 1) {
        WXU(usrnum)->moved = TRUE;
        stlcpy(wxcfg.bbsloc, reset ? "" : text, sizeof(wxcfg.bbsloc));
        wxfmt(what, sizeof(what), "BBS location = %.60s", reset ? "(ELWWX.MSG)" : text);
    } else if (n == 2) {
        m = atoi(text);
        if (!reset && (m < 1 || m > 120 || strspn(text, "0123456789") != strlen(text))) {
            bad = "a number from 1 to 120";
        } else {
            wxcfg.cachemin = (SHORT)(reset ? 0 : m);
        }
        wxfmt(what, sizeof(what), "cache minutes = %.20s", reset ? "(ELWWX.MSG)" : text);
    } else {
        if (reset) {
            wxcfg.units[0] = '\0';
        } else if (sameas(text, "AUTO") || sameas(text, "METRIC") || sameas(text, "IMPERIAL")) {
            stlcpy(wxcfg.units, text, sizeof(wxcfg.units));
            for (m = 0; wxcfg.units[m] != '\0'; m++) {
                wxcfg.units[m] = (CHAR)toupper((UCHAR)wxcfg.units[m]);
            }
        } else {
            bad = "AUTO, METRIC or IMPERIAL";
        }
        wxfmt(what, sizeof(what), "units = %.20s", reset ? "(ELWWX.MSG)" : text);
    }
    setmbk(wxmsg);
    if (bad != NULL) {
        prfmsg(WXSETBAD, bad);
        rstmbk();
    } else {
        rstmbk();
        wxcfgsave(what);
        setmbk(wxmsg);
        prfmsg(WXSETOK);
        rstmbk();
    }
    wxsetmenu();
}

/* wxask - ask which place */
static VOID
wxask(INT sub)
{
    struct wxdata *d = wxfind(WXU(usrnum)->key);

    setmbk(wxmsg);
    prfmsg(WXASKLOC, d != NULL ? d->loc.name : "here");
    rstmbk();
    usrptr->substt = sub;
}

/* wxlookup - show now or forecast for the place the user typed (empty = theirs) */
static VOID
wxlookup(INT want)
{
    struct wxusr *u = WXU(usrnum);
    CHAR text[WXQLEN];
    GBOOL autoq = FALSE;

    rstrin();
    stlcpy(text, skpwht(input), sizeof(text));
    if (text[0] == '\0') {
        if (u->loc.name[0] != '\0' && u->key[0] != '\0' && u->stage == WXS_IDLE && u->url == NULL) {
            u->global = FALSE;              /* ENTER means "the place on screen" */
            u->want = want;
            u->autoq = FALSE;
            u->tryn = 0;
            if (wxfind(u->key) != NULL) {
                wxdeliver(usrnum);          /* it has already been sent... */
                clrprf();                   /* ...so the caller must not send it again */
                return;
            }
            u->stage = WXS_NEEDWX;          /* stale: ask again for the same spot */
            usrptr->substt = WXM_WAIT;
            setmbk(wxmsg);
            prfmsg(WXLOOK, u->loc.name);
            rstmbk();
            return;
        }
        wxuserloc(usrnum, text, sizeof(text));
        autoq = TRUE;
    }
    u->global = FALSE;
    wxrequest(usrnum, text, want, autoq);
    usrptr->substt = WXM_WAIT;
    setmbk(wxmsg);
    prfmsg(WXLOOK, text);
    rstmbk();
}

/* wxmain - input routine while the user is in the module */
static GBOOL
wxmain(VOID)
{
    struct wxusr *u = WXU(usrnum);
    CHAR c;

    switch (usrptr->substt) {
    case 0: {                               /* just entered */
        CHAR text[WXQLEN];

        wxuserloc(usrnum, text, sizeof(text));
        wxrequest(usrnum, text, WXW_NOW, TRUE);
        usrptr->substt = WXM_WAIT;
        setmbk(wxmsg);
        prfmsg(WXLOOK, text);
        rstmbk();
        break;
    }
    case WXM_WAIT:
        break;                              /* the pump will answer */
    case WXM_PICK: {
        INT k = (margc > 0 && isdigit((UCHAR)margv[0][0])) ? atoi(margv[0]) : 0;

        setmbk(wxmsg);
        if (k >= 1 && k <= u->ncand) {
            rstmbk();
            wxchoose(k - 1);
            usrptr->substt = WXM_WAIT;
        } else if (margc == 0 || margv[0][0] == '\0') {
            u->ncand = 0;
            prfmsg(WXPKCAN);
            prfmsg(wxsysop() ? WXMPROMS : WXMPROM);
            rstmbk();
            usrptr->substt = WXM_MENU;
        } else {
            prfmsg(WXPKFTR, u->ncand);
            rstmbk();
        }
        break;
    }
    case WXM_PAUSE:
        rstrxf();                           /* give the pager back */
        wxshownow(usrnum);
        usrptr->substt = WXM_MENU;
        return 1;
    case WXM_ASKF:
        wxlookup(WXW_FCST);
        break;
    case WXM_ASKL:
        wxlookup(WXW_NOW);
        break;
    case WXM_SET:
        c = (CHAR)(margc > 0 ? tolower((UCHAR)margv[0][0]) : '\0');
        if (wxsysop() && c == 'x' && u->moved) {
            u->moved = FALSE;               /* look their place up afresh */
            usrptr->substt = 0;
            return wxmain();
        }
        if (!wxsysop() || c == 'x') {
            wxshownow(usrnum);
            usrptr->substt = WXM_MENU;
            return 1;
        }
        if (c >= '1' && c <= '3' && margv[0][1] == '\0') {
            wxsetask(c - '0');
        } else if (c == 'r') {
            wxcfg.bbsloc[0] = '\0';
            wxcfg.units[0] = '\0';
            wxcfg.cachemin = 0;
            u->moved = TRUE;
            wxcfgsave("all settings back to ELWWX.MSG");
            wxsetmenu();
        } else {
            wxsetmenu();
        }
        break;
    case WXM_SETV:
        if (!wxsysop()) {                   /* key taken away while typing */
            wxshownow(usrnum);
            usrptr->substt = WXM_MENU;
            return 1;
        }
        wxsetval();
        break;
    case WXM_MENU:
    default:
        c = (CHAR)tolower((UCHAR)margv[0][0]);
        if (c == 'x') {
            setmbk(wxmsg);
            prfmsg(WXLEAVE);
            rstmbk();
            outprf(usrnum);
            usrptr->substt = 0;
            return 0;
        } else if (c == 'f') {
            wxask(WXM_ASKF);
        } else if (c == 'l') {
            wxask(WXM_ASKL);
        } else if (c == 'u') {
            struct wxdata *d = wxfind(u->key);
            GBOOL now = (d != NULL) ? wxmetric(usrnum, d->loc.cc) : TRUE;

            u->units = now ? WXU_IMPER : WXU_METRIC;
            wxshownow(usrnum);
            return 1;
        } else if (c == 's' && wxsysop()) {
            if (wxcfgf != NULL) {
                wxsetmenu();
            } else {
                setmbk(wxmsg);
                prfmsg(WXSETNO);
                rstmbk();
                wxprompt();
            }
        } else if (c == '\0') {
            wxshownow(usrnum);
            return 1;
        } else {
            setmbk(wxmsg);
            prfmsg(WXNOGOOD);
            rstmbk();
        }
        break;
    }
    outprf(usrnum);
    return 1;
}

/* wxglobal - /weather and /forecast work from anywhere */
INT
wxglobal(VOID)
{
    struct wxusr *u = WXU(usrnum);
    INT want;
    CHAR text[WXQLEN];

    if (u->gpick) {                         /* the answer to a "did you mean" list */
        INT k = (margc > 0 && isdigit((UCHAR)margv[0][0])) ? atoi(margv[0]) : 0;

        if (k >= 1 && k <= u->ncand) {
            wxchoose(k - 1);                /* the pump delivers it */
            outprf(usrnum);
            return 1;
        }
        u->gpick = FALSE;
        u->ncand = 0;
        if (margc == 0 || margv[0][0] != '/') {
            setmbk(wxmsg);
            prfmsg(WXPKCAN);
            rstmbk();
            outprf(usrnum);
            return 1;
        }                                   /* a new command: carry on below */
    }
    if (u->gpause) {                        /* the key that ends a /forecast */
        u->gpause = FALSE;
        rstrxf();
        clrprf();
        return 1;
    }
    if (sameas(margv[0], "/weather")) {
        want = WXW_NOW;
    } else if (sameas(margv[0], "/forecast")) {
        want = WXW_FCST;
    } else {
        return 0;
    }
    if (margc > 1) {                        /* /weather paris */
        INT cmdlen = (INT)strlen(margv[0]); /* before rstrin() joins the words */

        rstrin();
        stlcpy(text, skpwht(input + cmdlen), sizeof(text));
    } else {
        wxuserloc(usrnum, text, sizeof(text));
    }
    u->global = TRUE;
    wxrequest(usrnum, text, want, margc <= 1);
    setmbk(wxmsg);
    prfmsg(WXLOOK, text);
    rstmbk();
    outprf(usrnum);
    return 1;
}

/* wxend - code boundary marker for GALEXCEP.OUT analysis */
VOID EXPORT
wxend(VOID)
{
}
