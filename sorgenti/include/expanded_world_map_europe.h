#ifndef EXPANDED_WORLD_MAP_EUROPE_H
#define EXPANDED_WORLD_MAP_EUROPE_H
/* Presentation-only IDs follow exact kExpandedNational2627 region 80 order.
 * First 49 match original TEAM.080 ordinals 0..48. Art positions refer to
 * the audited 1671x941 Europe PNG; flags use 1664x936 reference units. */
enum { RM_EUROPE_LEGACY_N=49, RM_EUROPE_N=55,
       RM_EUROPE_SRB=49, RM_EUROPE_KOS=54, RM_EUROPE_MNE=55 };
#define RM_EUROPE_BASE_FNV 0x63f8fba9u
#define RM_EUROPE_MASK_FNV 0x38f020bfu
static const ExpRegionMapEntry rm_europe[]={
    {"ALBANIA","ALB",NULL,964,750,968,754,0,{{0,0}}},
    {"ARMENIA","ARM",NULL,1294,677,1299,681,0,{{0,0}}},
    {"AUSTRIA","AUT",NULL,885,606,889,609,0,{{0,0}}},
    {"AZERBAIJAN","AZE",NULL,1374,688,1380,692,0,{{0,0}}},
    {"BELARUS","BLR",NULL,1110,481,1115,484,0,{{0,0}}},
    {"BELGIUM","BEL",NULL,739,522,742,529,0,{{0,0}}},
    {"BULGARIA","BUL",NULL,1060,706,1064,710,0,{{0,0}}},
    {"CROATIA","CRO",NULL,915,649,919,652,0,{{0,0}}},
    {"CYPRUS","CYP",NULL,1204,855,1209,860,0,{{0,0}}},
    {"CZECHIA","CZE","CZECH REP.",893,553,897,556,0,{{0,0}}},
    {"DENMARK","DEN",NULL,827,431,830,433,0,{{0,0}}},
    {"ENGLAND","ENG",NULL,636,482,639,485,0,{{0,0}}},
    {"ESTONIA","EST",NULL,1071,391,1076,393,0,{{0,0}}},
    {"FAROE ISLANDS","FRO","FAROE ISLES",660,265,663,266,0,{{0,0}}},
    {"FINLAND","FIN",NULL,1074,314,1079,316,0,{{0,0}}},
    {"FRANCE","FRA",NULL,666,618,669,621,0,{{0,0}}},
    {"GEORGIA","GEO",NULL,1277,645,1282,648,0,{{0,0}}},
    {"GERMANY","GER",NULL,814,528,817,531,0,{{0,0}}},
    {"GREECE","GRE",NULL,988,782,992,782,0,{{0,0}}},
    {"NETHERLANDS","NED","HOLLAND",748,490,751,499,0,{{0,0}}},
    {"HUNGARY","HUN",NULL,984,619,988,622,0,{{0,0}}},
    {"ICELAND","ISL",NULL,578,224,580,225,0,{{0,0}}},
    {"ISRAEL","ISR",NULL,1254,872,1259,881,0,{{0,0}}},
    {"ITALY","ITA",NULL,805,659,808,663,0,{{0,0}}},
    {"LATVIA","LVA",NULL,1077,430,1082,432,0,{{0,0}}},
    {"LIECHTENSTEIN","LIE",NULL,819,607,814,610,0,{{0,0}}},
    {"LITHUANIA","LTU",NULL,1043,461,1047,463,0,{{0,0}}},
    {"LUXEMBOURG","LUX",NULL,761,554,764,554,0,{{0,0}}},
    {"NORTH MACEDONIA","MKD","FYR MACEDONIA",999,740,995,738,0,{{0,0}}},
    {"MALTA","MLT",NULL,843,870,847,875,0,{{0,0}}},
    {"MOLDOVA","MDA",NULL,1110,603,1115,606,0,{{0,0}}},
    {"NORTHERN IRELAND","NIR",NULL,530,404,532,406,0,{{0,0}}},
    {"NORWAY","NOR",NULL,856,318,860,320,0,{{0,0}}},
    {"POLAND","POL",NULL,984,516,988,519,0,{{0,0}}},
    {"PORTUGAL","POR",NULL,409,740,411,744,0,{{0,0}}},
    {"REPUBLIC OF IRELAND","IRL","REPUBLIC IRELAND",504,445,506,447,0,{{0,0}}},
    {"ROMANIA","ROU",NULL,1054,643,1058,646,0,{{0,0}}},
    {"RUSSIA","RUS",NULL,1219,404,1224,406,0,{{0,0}}},
    {"SAN MARINO","SMR",NULL,842,693,846,697,0,{{0,0}}},
    {"SCOTLAND","SCO",NULL,607,368,610,370,0,{{0,0}}},
    {"SLOVAKIA","SVK",NULL,966,579,970,582,0,{{0,0}}},
    {"SLOVENIA","SVN",NULL,874,643,878,646,0,{{0,0}}},
    {"SPAIN","ESP",NULL,508,740,510,744,0,{{0,0}}},
    {"SWEDEN","SWE",NULL,964,275,968,276,0,{{0,0}}},
    {"SWITZERLAND","SUI",NULL,784,612,787,615,0,{{0,0}}},
    {"TURKEY","TUR",NULL,1197,761,1202,765,0,{{0,0}}},
    {"UKRAINE","UKR",NULL,1166,564,1171,567,0,{{0,0}}},
    {"WALES","WAL",NULL,575,483,577,486,0,{{0,0}}},
    {"SERBIA","SRB","YUGOSLAVIA",985,678,989,682,0,{{0,0}}},
    {"ANDORRA","AND",NULL,604,695,607,699,0,{{0,0}}},
    {"BOSNIA AND HERZEGOVINA","BIH","BOSNIA-HERZ.",933,684,937,688,0,{{0,0}}},
    {"GIBRALTAR","GIB",NULL,452,822,454,826,0,{{0,0}}},
    {"KAZAKHSTAN","KAZ",NULL,1323,521,1329,524,0,{{0,0}}},
    {"KOSOVO","KOS",NULL,1017,708,993,712,0,{{0,0}}},
    {"MONTENEGRO","MNE",NULL,952,716,956,717,0,{{0,0}}},
};
_Static_assert(sizeof rm_europe/sizeof rm_europe[0]==RM_EUROPE_N,"Europe art count");
_Static_assert((unsigned)RM_EUROPE_N<=(unsigned)EXP_REGION_MAP_MAX,"Europe art capacity");
static inline int rm_europe_mask_matches(unsigned focus,unsigned id,int legacy)
{
    return id==focus || (legacy && focus==RM_EUROPE_SRB &&
                        (id==RM_EUROPE_KOS||id==RM_EUROPE_MNE));
}
#endif
