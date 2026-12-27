#include "worst.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Compatibility preprocessor for indentation-delimited blocks.
 * It translates the first supported indentation form into the existing
 * brace/semicolon grammar, so the mature parser and both backends remain
 * the single source of truth.
 */
typedef struct { char *p; size_t n, cap; } Buffer;
static void putn(Buffer *b, const char *s, size_t n) {
    if (b->n + n + 1 > b->cap) {
        size_t c = b->cap ? b->cap : 256;
        while (c < b->n + n + 1) c *= 2;
        b->p = xrealloc(b->p, c); b->cap = c;
    }
    memcpy(b->p + b->n, s, n); b->n += n; b->p[b->n] = 0;
}
static void putsb(Buffer *b, const char *s) { putn(b, s, strlen(s)); }
static int block_header(const char *s, size_t n) {
    while (n && isspace((unsigned char)s[n-1])) n--;
    if (!n || s[n-1] != ':') return 0;
    while (n && isspace((unsigned char)*s)) { s++; n--; }
    static const char *kw[] = {"fn ", "pub fn ", "if ", "else:", "else if ", "while ", "for ", "unsafe:", NULL};
    for (int i=0; kw[i]; i++) {
        size_t k=strlen(kw[i]);
        if (n>=k && !memcmp(s,kw[i],k)) return 1;
    }
    return 0;
}
static int has_explicit_brace(const char *s, size_t n) {
    int q=0, esc=0;
    for(size_t i=0;i<n;i++){
        char c=s[i];
        if(q){ if(esc) esc=0; else if(c=='\\') esc=1; else if(c==q) q=0; continue; }
        if(c=='"'||c=='\''){q=c;continue;}
        if(c=='/'&&i+1<n&&s[i+1]=='/') break;
        if(c=='{'||c=='}') return 1;
    }
    return 0;
}
char *normalize_indentation_source(const char *filename, const char *src) {
    (void)filename;
    int enabled=0;
    for(const char *p=src; *p; ) {
        const char *e=strchr(p,'\n'); size_t n=e?(size_t)(e-p):strlen(p);
        size_t i=0; while(i<n&&(p[i]==' '||p[i]=='\t')) i++;
        if(i<n && block_header(p+i,n-i)){ enabled=1; break; }
        p=e?e+1:p+n;
    }
    if(!enabled) return xstrdup(src);
    Buffer out={0}; size_t stack[256]; size_t depth=0;
    const char *p=src; int line_no=0; int brace_depth=0;
    while(*p) {
        const char *e=strchr(p,'\n'); size_t n=e?(size_t)(e-p):strlen(p); line_no++;
        size_t ind=0; while(ind<n && p[ind]==' ') ind++;
        if(ind<n && p[ind]=='\t') {
            SrcLoc l={filename,line_no,(int)ind+1};
            worst_error(l,"tabs are not allowed for indentation; use spaces");
            free(out.p); return xstrdup(src);
        }
        const char *s=p+ind; size_t len=n-ind;
        size_t end=len; while(end && (s[end-1]==' '||s[end-1]=='\r'||s[end-1]=='\t')) end--;
        if(end==0 || (end>=2 && s[0]=='/' && s[1]=='/')) {
            putn(&out,p,n); putsb(&out,"\n"); p=e?e+1:p+n; continue;
        }
        if(brace_depth==0) {
            while(depth && ind<=stack[depth-1]) { putsb(&out,"}\n"); depth--; }
            if(block_header(s,end)) {
                putn(&out,s,end-1); putsb(&out," {\n");
                if(depth>=256){ SrcLoc l={filename,line_no,1}; worst_error(l,"indentation nesting exceeds 256 levels"); free(out.p); return xstrdup(src); }
                stack[depth++]=ind;
                p=e?e+1:p+n; continue;
            }
            if(depth && ind<stack[depth-1]) { SrcLoc l={filename,line_no,1}; worst_error(l,"inconsistent indentation"); }
        }
        putn(&out,s,len);
        if(has_explicit_brace(s,len)) {
            for(size_t j=0;j<len;j++){ if(s[j]=='{') brace_depth++; else if(s[j]=='}'&&brace_depth>0) brace_depth--; }
        } else if(depth && end && s[end-1]!=';' && s[end-1]!=',' ) {
            putsb(&out,";");
        }
        putsb(&out,"\n");
        p=e?e+1:p+n;
    }
    while(depth-- > 0) putsb(&out,"}\n");
    return out.p ? out.p : xstrdup(src);
}
