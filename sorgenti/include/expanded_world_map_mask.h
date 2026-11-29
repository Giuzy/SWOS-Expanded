#ifndef EXPANDED_WORLD_MAP_MASK_H
#define EXPANDED_WORLD_MAP_MASK_H
/* Pixel geometry of the approved 1536x1024 artwork only, NOT sporting data. */
typedef struct { int x,y; } WmPoint;
static int wm_inside(int x,int y,const WmPoint *p,unsigned n)
{
    int in=0;
    for(unsigned i=0,j=n-1;i<n;j=i++) {
        if((p[i].y>y)!=(p[j].y>y)) {
            double cross=p[i].x+(double)(p[j].x-p[i].x)*(y-p[i].y)/(p[j].y-p[i].y);
            if(x<cross)in=!in;
        }
    }
    return in;
}
#define WM_POLY(p) wm_inside(x,y,p,sizeof(p)/sizeof((p)[0]))
static unsigned wm_mask_region(int x,int y,const unsigned char *rgba)
{
    static const WmPoint eu[]={{515,90},{1020,90},{1020,182},{1002,213},{990,251},{976,276},{953,297},{934,311},{951,337},{964,361},{943,377},{905,391},{862,390},{820,414},{786,445},{660,441},{505,445}};
    static const WmPoint af[]={{550,438},{790,438},{835,468},{849,497},{870,542},{920,569},{926,780},{827,845},{550,850}};
    static const WmPoint sa[]={{228,551},{260,541},{287,518},{515,511},{535,901},{218,901}};
    static const WmPoint na[]={{0,90},{620,90},{620,185},{545,200},{520,282},{512,510},{287,518},{260,541},{228,551},{0,551}};
    static const WmPoint as[]={{785,445},{820,414},{862,390},{905,391},{943,377},{964,361},{951,337},{934,311},{953,297},{976,276},{990,251},{1002,213},{1020,182},{1020,90},{1536,90},{1536,565},{1340,565},{1325,631},{1100,640},{930,575},{870,550},{849,497},{835,468}};
    static const WmPoint oc[]={{1120,625},{1325,631},{1340,565},{1536,565},{1536,895},{1120,895}};
    static const WmPoint afc[]={{1072,366},{1088,330},{1116,302},{1140,283},{1180,273},{1225,271},{1260,280},{1283,303},{1290,329},{1287,350},{1269,369}};
    static const WmPoint ofc[]={{1220,735},{1220,713},{1231,691},{1254,676},{1276,666},{1307,665},{1337,675},{1352,692},{1337,693},{1320,687},{1290,687},{1264,700},{1251,717},{1255,730},{1275,745},{1304,744},{1338,729},{1351,726},{1346,743},{1330,755},{1305,766},{1274,766},{1247,757},{1230,746}};
    static const int badges[][4]={{275,295,63,60},{782,281,79,76},{375,635,59,60},{766,600,75,72}};
    static const int plaques[][4]={{174,349,379,402},{711,355,860,406},{278,680,471,735},{698,657,838,709},{1116,370,1248,422},{1218,765,1348,817}};
    const int r=rgba[0],g=rgba[1],b=rgba[2];
    if(rgba[3]!=255 || g<=r+20 || g<=b+24 || g<=45)return 0;
    for(unsigned i=0;i<sizeof badges/sizeof badges[0];++i){
        double dx=(double)(x-badges[i][0])/badges[i][2],dy=(double)(y-badges[i][1])/badges[i][3];
        if(dx*dx+dy*dy<=1.0)return 0;
    }
    if(WM_POLY(afc)||WM_POLY(ofc))return 0;
    for(unsigned i=0;i<sizeof plaques/sizeof plaques[0];++i){
        const int *q=plaques[i];
        if(x>=q[0]&&x<=q[2]&&y>=q[1]&&y<=q[3]){
            WmPoint p[]={{q[0]+14,q[1]},{q[2]-14,q[1]},{q[2],q[1]+12},{q[2],q[3]-12},{q[2]-14,q[3]},{q[0]+14,q[3]},{q[0],q[3]-12},{q[0],q[1]+12}};
            if(WM_POLY(p))return 0;
        }
    }
    if(WM_POLY(oc))return 85;
    if(WM_POLY(as))return 84;
    if(WM_POLY(na))return 83;
    if(WM_POLY(sa))return 82;
    if(WM_POLY(af))return 81;
    if(WM_POLY(eu))return 80;
    return 0;
}
#undef WM_POLY
#endif
