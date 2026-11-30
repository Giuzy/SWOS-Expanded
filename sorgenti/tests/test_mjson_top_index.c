/* v00.13.376 mjson top-level index: every lookup answers exactly like the
 * plain mjson_find (type, pointer, length), and the index stays off for
 * invalid documents and duplicate top-level keys. Isolated C. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "mjson.h"
void *swos_io_realloc(void *p,unsigned n){return realloc(p,n);}
void *swos_io_alloc(unsigned n){return malloc(n);}
void swos_io_free(void *p){free(p);}
static int fails;
static void same(const char *doc,int n,const char *path)
{
    const char *p1=NULL,*p2=NULL;
    int l1=-7,l2=-7,t1,t2,b;
    t1=mjson_find(doc,n,path,&p1,&l1);
    b=mjson_top_index_begin(doc,n);
    t2=mjson_find(doc,n,path,&p2,&l2);
    mjson_top_index_end(b);
    if(t1!=t2 || (t1!=MJSON_TOK_INVALID && (p1!=p2 || l1!=l2))) {
        printf("FAIL path=%s t=%d/%d l=%d/%d\n",path,t1,t2,l1,l2);++fails;
    }
}
int main(void)
{
    static const char *paths[]={"$.a","$.b","$.c","$.c.x","$.c.y","$.c.z.k","$.d","$.d[1]",
        "$.e","$.f","$.g","$.missing","$.c.missing","$.s","$.big","$","$.n.m",NULL};
    static const char *docs[]={
        "{\"a\":1,\"b\":\"x\\\"y\",\"c\":{\"x\":true,\"y\":null,\"z\":{\"k\":[1,2]}},"
        "\"d\":[1,{\"q\":2},3],\"e\":false,\"f\":-12,\"g\":null,\"s\":\"\",\"big\":\"0123456789abcdef\",\"n\":3}\n",
        "{\"a\":1,\"a\":2,\"b\":3}",              /* duplicate: index off */
        "{\"a\":1,\"b\":[1,2}",                   /* invalid: index off */
        "  {\"c\":{\"x\":1},\"a\":[]}  \n\n",
        "{}",
        NULL};
    int i,j,b;
    for(i=0;docs[i];++i)for(j=0;paths[j];++j)same(docs[i],(int)strlen(docs[i]),paths[j]);
    b=mjson_top_index_begin(docs[1],(int)strlen(docs[1]));
    if(b){printf("FAIL duplicate indexed\n");++fails;mjson_top_index_end(b);}
    b=mjson_top_index_begin(docs[2],(int)strlen(docs[2]));
    if(b){printf("FAIL invalid indexed\n");++fails;mjson_top_index_end(b);}
    b=mjson_top_index_begin(docs[0],(int)strlen(docs[0]));
    if(!b){printf("FAIL valid not indexed\n");++fails;}
    if(mjson_top_index_begin(docs[3],(int)strlen(docs[3]))){printf("FAIL nested begin\n");++fails;}
    {   /* another buffer while active: plain search */
        const char *p=NULL;int l=0;
        if(mjson_find(docs[3],(int)strlen(docs[3]),"$.c.x",&p,&l)!=MJSON_TOK_NUMBER || l!=1){printf("FAIL other buffer\n");++fails;}
    }
    mjson_top_index_end(b);
    {   long v=0;char str[16];
        b=mjson_top_index_begin(docs[0],(int)strlen(docs[0]));
        if(mjson_get_long(docs[0],(int)strlen(docs[0]),"$.f",&v)<=0 || v!=-12){printf("FAIL get_long\n");++fails;}
        if(mjson_get_string(docs[0],(int)strlen(docs[0]),"$.b",str,sizeof str)!=3 || strcmp(str,"x\"y")){printf("FAIL get_string\n");++fails;}
        mjson_top_index_end(b);
    }
    printf("MJSON_TOP_INDEX_SAME_ANSWERS=%s\n",fails?"FAIL":"PASS");
    return fails?1:0;
}
