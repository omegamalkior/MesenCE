#pragma once
namespace NesPanorama {
constexpr int MaxCanvas = 4096;
constexpr bool Equal(const char* a, const char* b) {
    if(!a || !b) return false;
    while(*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}
// An absent variable and the frontend's declared default are equivalent.
// A fixed or original selection always takes priority over the display.
constexpr int Mode(const char* value) {
    return !value || !*value || Equal(value,"auto") ? -1 :
           Equal(value,"16:9") ? 85 : Equal(value,"16:10") ? 64 :
           Equal(value,"21:9") ? 152 : Equal(value,"32:9") ? 299 : 0;
}
constexpr int Side(int mode, int aspect, bool specialized, int legacy) {
    if(mode >= 0) return mode;
    if(specialized && legacy != 0) return 0;
    if(aspect <= 0) aspect = 1778;
    long long half = (120LL * aspect + 500) / 1000;
    if(half <= 128) return 0;
    return int(half > MaxCanvas/2 ? MaxCanvas/2 : half) - 128;
}
constexpr bool UseLegacy(int mode, bool specialized, int legacy) {
    return mode == -1 && specialized && legacy >= 1 && legacy <= 5;
}
}
