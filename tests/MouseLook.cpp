#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "../src/MouseLook.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>
using namespace shoulder;
struct Mouse {
    HWND window=reinterpret_cast<HWND>(1);
    POINT current{600,400},middle{600,400},bias{};
    bool readable=true,warp=true,hasCenter=true;
    unsigned warps{};
    bool center(POINT &p){p=middle;return hasCenter;}
    bool position(POINT &p){p=current;return readable;}
    bool recenter(POINT p){++warps;if(!warp)return false;current={p.x+bias.x,p.y+bias.y};return true;}
};
int main(){
    // Real integration algorithm, including the warp and post-warp read.
    // Mixed DPI, odd client sizes and negative monitor origins remain in one
    // physical coordinate space. Stationary frames cannot accumulate motion.
    for(auto center:{POINT{600,400},POINT{1920,1080},POINT{-961,721}})
    for(auto bias:{POINT{0,0},POINT{1,-1},POINT{-2,3}}){
        Mouse mouse;mouse.middle=center;mouse.current=center;mouse.bias=bias;
        MouseLook look;assert(look.sample(mouse).valid);
        mouse.current.x+=14;mouse.current.y-=9;
        auto moved=look.sample(mouse);assert(moved.valid&&moved.x==14&&moved.y==-9);
        for(int frame=0;frame<600;++frame){auto idle=look.sample(mouse);assert(idle.valid&&idle.x==0&&idle.y==0);}
        mouse.current.x-=8;auto reverse=look.sample(mouse);assert(reverse.x==-8&&reverse.y==0);
        mouse.middle.x+=300;auto resize=look.sample(mouse);assert(resize.valid&&resize.x==0&&resize.y==0);
        mouse.window=reinterpret_cast<HWND>(2);mouse.current.x+=100;
        auto newWindow=look.sample(mouse);assert(newWindow.valid&&newWindow.x==0);
        look.reset();mouse.current.y-=100;assert(look.sample(mouse).y==0);
    }
    Mouse mouse;MouseLook look;assert(look.sample(mouse).valid);
    for(int i=0;i<60;++i){auto idle=look.sample(mouse);assert(idle.x==0&&idle.y==0&&!idle.recentered);}
    assert(mouse.warps==0); // no synthetic movement on an idle centered cursor
    mouse.current.x+=50;mouse.warp=false;assert(!look.sample(mouse).valid);
    for(int i=0;i<20;++i)assert(!look.sample(mouse).valid); // failed warp never becomes a repeated delta
    mouse.warp=true;auto recover=look.sample(mouse);assert(recover.valid&&recover.x==0&&recover.y==0);
    mouse.readable=false;assert(!look.sample(mouse).valid);mouse.readable=true;
    mouse.current.x+=90;assert(look.sample(mouse).x==0);
    mouse.hasCenter=false;assert(!look.sample(mouse).valid);mouse.hasCenter=true;assert(look.sample(mouse).x==0);
    puts("Mouse look: physical coordinates, clamp/rounding bias, 5400 stationary frames, real/reverse movement, failed warp/read, resize/window change and capture reset passed.");
}
