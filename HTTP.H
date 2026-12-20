/*****************************************************************************
 *                                                                           *
 *    Basic HTTP client for socket programming for HTTP GET/POST             *
 *                                                                           *
 *    Initial development: Rick Hadsall, January 31, 2021                    *
 *                                                                           *
 ****************************************************************************/

#ifndef __HTTPCLIENT_H
#define __HTTPCLIENT_H

#ifdef __cplusplus
extern "C" {
#endif // __cplusplus


/* 
  Defaults for the URL struct. A lot of these are arbitrary, with the
  generally accepted URL string length of 2048 bytes being a thing.
  
  Some of these are abitrary and if used to the max will exceed 2048. 
*/

#define DEFAULTHTTPPORT 80         /* Default port, HTTP port 80           */
#define HTTPSCHEMEMAX 40           /* Maximum length of scheme (arbitrary) */
#define HTTPUSERNAMEMAX 100        /* Maximum length of username (arb.)    */
#define HTTPPASSWORDMAX 100        /* Maximum length of password (arb.)    */
#define HTTPHOSTMAX 255            /* Max length of FQDN - from spec       */
#define HTTPPATHMAX 2000           /* Max length of Path (arbitrary)       */
#define HTTPQUERYMAX 2000          /* Max length of Query (arbitrary)      */
#define HTTPFRAGMENTMAX 255        /* Max length of Fragment (arb.)        */
#define HTTPQUERYKEYMAX 500        /* Max length of query key (arb.)       */
#define HTTPQUERYVALUEMAX 500      /* Max length of query value (arb.)     */
#define HTTPMAXURLLENGTH 2048      /* Max length of the entire URL string  */

/*

defines for url.method:

GET    - query the server for the querystring, passed in URL
HEAD   - like GET but without the data, just the header - useful for testing
POST   - send data to server in the body, can create duplicates
PUT    - like POST, but replaces the record fully
PATCH  - like POST, but unlike PUT, updates the record partially
DELETE - like POST, but deletes the resource
OPTIONS- returns the resource's capabilities

*/

#define HTTPMETHODGET     0        /* Send request as GET                  */
#define HTTPMETHODHEAD    1        /* Send request as HEAD (no data reply) */
#define HTTPMETHODOPTIONS 2        /* Send request as OPTIONS              */
#define HTTPMETHODPOST    3        /* Send request as POST (Query in body) */
#define HTTPMETHODPUT     4        /* Send request as PUT (POST variant)   */
#define HTTPMETHODDELETE  5        /* Send request as DELETE (POST var.)   */
#define HTTPMETHODPATCH   6        /* Send request as PATCH (POST var.)    */

/*
Some convenient defines for parsing k/v pairs
*/

#define HTTPQUERYDELIMITER '='     /* Default query k/v delimiter          */
#define HTTPJSONDELIMITER ':'      /* Default JSON k/v delimiter



/* 
   http status codes:
  
   1xx - informational
   2xx - success
   3xx - redirection
   4xx - client error
   5xx - server error
*/

#define MAXHTTPURL     2083
#define MAXHTTPSCHEME    20
#define MAXHTTPUSER     255
#define MAXHTTPPASS     255
#define MAXHTTPHOST     253
#define MAXHTTPPATH    2048
#define MAXHTTPQRY     1024
#define MAXHTTPFRG      255        
#define MAXHTTPREQ     8192
#define MAXHTTPCTYPE     64

#define MAXHTTPSTATUS     46
#define MAXHTTPVERSION     8
#define MAXHTTPSTSRSN     31
#define MAXHTTPXFERENC    28
#define MAXHTTPRESHDR   8192

struct RESPONSE {                    /* HTTP response                        */
	CHAR statusline[MAXHTTPSTATUS];    /* Status line: HTTP/1.1 200 OK         */
	CHAR httpversion[MAXHTTPVERSION];  /* HTTP version                         */
	SHORT statuscode;                  /* HTTP status code                     */
	CHAR statusreason[MAXHTTPSTSRSN];  /* HTTP status reason                   */
	INT contentlength;                 /* Content-Length header                */
	CHAR contenttype[MAXHTTPCTYPE];    /* Content-Type header (text/html)      */
	CHAR transferencoding[MAXHTTPXFERENC];          /* Transfer-Encoding: chunked?          */
	CHAR headers[MAXHTTPRESHDR];       /* All headers in response below status */
	CHAR *body;                        /* response body                        */
};


/* 

URL struct - deconstructing the URL to make HTTP calls

URL format is:
 scheme ":" [ "//" ] [ username ":" password "@" ] host [ ":" port ] [ "/" ] [ path ] [ "?" query ] [ "#" fragment ]

Relative URL is path/query/fragment only.

Bracketed elements are entirely optional.
 
On sizing - technically there are no rules on any of these, other than a URL is generally 2048 or less.

*/ 

#define HTTPERROK	     0           /* No error                             */
#define HTTPERRBADURL  1           /* bad URL format                       */
#define HTTPERRBADHOST 2           /* bad Host string                      */
#define HTTPERRBADDNS  3           /* DNS lookup failed                    */
#define HTTPERRBADCON  4           /* connection failed                    */
#define HTTPERRSEND    5           /* send error                           */
#define HTTPERRRECV    6           /* receiving error                      */
#define HTTPERRBODYNUL 7           /* missing BODY for POST-type request   */
#define HTTPERRNOTYPE  8           /* missing content type for POST-type   */
#define HTTPERRNOCBK   9           /* missing callback function            */
#define HTTPERRBUSY   10          /* channel already has a request active */
#define HTTPERRNOMEM   11          /* out of memory for the request        */
#define HTTPERRABORT   12          /* user hung up, request abandoned      */

struct URL {                       /* parsed URL                           */
	CHAR url[MAXHTTPURL];            /* full URL, for parsing                */
	CHAR scheme[MAXHTTPSCHEME];      /* scheme, without ":" and "//"         */
	CHAR username[MAXHTTPUSER];      /* username, default: NULL              */
	CHAR password[MAXHTTPPASS];      /* password, default: NULL              */
	CHAR host[MAXHTTPHOST];          /* hostname or IP address               */
	SHORT port;                      /* port, default: 80, MAX 65535         */
	CHAR path[MAXHTTPPATH];          /* path, without lead /, default: NULL  */
	CHAR query[MAXHTTPQRY];          /* query, default: NULL                 */
	CHAR fragment[MAXHTTPFRG];       /* fragment, default: NULL              */
	CHAR request[MAXHTTPREQ];        /* Request body, NULL before parse      */
	CHAR *body;                      /* POST body, default: NULL             */
	CHAR bodytype[MAXHTTPCTYPE];     /* body content type (text/plain, etc.) */
	SHORT method;                    /* method, default HTTPMETHODGET        */
	struct RESPONSE response;        /* response, NULL before fetch          */
	SHORT error;                     /* error code from HTTP client          */
	SHORT usrnum;                    /* channel number requesting this       */
  VOID (*callbk)(                  /* app call-back vector (w/curusr() set)*/
          struct URL *URLptr);     /* pointer to this structure            */
};


/* Query parameter key/value pairs - ?name=rick, name=key, rick=value      */
struct URL_PARAM {
	CHAR *key;                       /* key, from key=value, no =            */
	CHAR *val;                      /* value, from key=value, no =          */
};

/* 

On sizes and limits of requests and responses:

Technically no limit is defined for an HTTP response or POST request, 
and the Content-Length header can be omitted from a response. This client 
should be improved to handle larger multi-chunk responses, or provide an 
overflow error.

*/

#ifdef GCDOS                       /* 16 bit: no structure may pass 64K    */
#define HTTPOSIZ 16384             /* max size of send-to-server buffer    */
#define HTTPISIZ 8192              /* max size of recv chunks fm server    */
#define HTTPRMAX 32000             /* max size of a whole apihttp() reply  */
#else
#define HTTPOSIZ 65535             /* max size of send-to-server buffer    */
#define HTTPISIZ 65535             /* max size of recv chunks fm server    */
#define HTTPRMAX HTTPISIZ          /* max size of a whole apihttp() reply  */
#endif
                                   
struct httpinf {                   /* HTTP client channel info (in VDA)    */
     CHAR sndbuf[HTTPOSIZ];        /* send-to-server output buffer         */
     UINT sbfcnt;                  /* number of bytes in buffer[]          */
     struct in_addr inaddr;        /* address of server (netw byte order)  */
     SHORT port;                   /* port for connection                  */
     INT socket;                   /* socket for connection to server      */
     USHORT sttime;                /* 16Hz timing of connect()             */
     struct dns dns;               /* DNS resolution information           */
     ULONG tckonl;                 /* lngtck when connected                */
     ULONG byttfc;                 /* bytes traffic (either direction)     */
     INT rcvwin;                   /* currently advertised receive window  */
     INT lstoba;                   /* last btuoba() (output room)          */
     struct URL *url;              /* Pointer to URL struct                */
};

#define strhascontent(s) ((s) && *(s))

VOID EXPORT
apihttp(                           /* make a HTTP request                  */
struct URL *url);                  /* URL struct with information          */

INT EXPORT                         /* 0 for success, -1 for error          */
prsurl(                            /* Parse a URL string into struct       */
struct URL *url,                   /* pointer to struct to store values    */
CHAR *urlstr);                     /* pointer to absolute/relative URL     */

INT EXPORT                         /* number of items, -1 for error        */
splpth(                            /* Splits a path into several strings   */
CHAR *path,                        /* Path to split                        */
CHAR **parts,                      /* Pointer to array of result strings   */
INT maxprt);                       /* Maximum number of parts to parse     */

INT EXPORT                         /* number of parsed items, -1 for error */
prsqry(                            /* Parse query string into k/v struct   */
CHAR *query,                       /* Query string to parse                */
CHAR delim,                        /* Delimiter separating pairs           */
struct URL_PARAM *params,          /* Array of url_param storing results   */
INT maxprm);                       /* Maximum number of params to parse    */


#ifdef __cplusplus
}; // extern "C"
#endif // __cplusplus

#endif // __HTTPCLIENT_H
