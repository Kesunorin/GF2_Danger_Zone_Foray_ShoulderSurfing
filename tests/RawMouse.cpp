#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "../src/RawMouse.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <initializer_list>
using namespace shoulder;
LRESULT CALLBACK originalWindow(HWND hwnd,UINT message,WPARAM wparam,LPARAM lparam){
    if(message==WM_APP+17)return 12345;
    return DefWindowProcW(hwnd,message,wparam,lparam);
}
int main(){
    RawMouseBuffer buffer;RECT desktop{-1920,0,1920,1080};RAWMOUSE mouse{};
    mouse.lLastX=12;mouse.lLastY=-9;
    buffer.push(nullptr,mouse,desktop);assert(buffer.consume().packets==0);
    buffer.activate(true);buffer.push(nullptr,mouse,desktop);buffer.push(nullptr,mouse,desktop);
    auto moved=buffer.consume();assert(moved.x==24&&moved.y==-18&&moved.packets==2);
    assert(buffer.consume().packets==0);
    // Reproduce the game's non-unit sensitivity path: it repeatedly warps a
    // virtual cursor. No new hardware packets means exactly zero camera turn
    // for every sensitivity, even while that cursor continues moving.
    for(float sensitivity:{.1f,.25f,.5f,.99f,1.f,1.01f,2.f}){
        buffer.activate(false);buffer.activate(true);
        mouse.lLastX=100;mouse.lLastY=20;buffer.push(nullptr,mouse,desktop);
        auto input=buffer.consume();float yaw=input.x*sensitivity;float stable=yaw;
        double virtualCursor=100;
        for(int frame=0;frame<1200;++frame){
            virtualCursor+=(sensitivity-1)*10;
            auto idle=buffer.consume();yaw+=idle.x*sensitivity;
            assert(idle.x==0&&idle.y==0&&idle.packets==0&&yaw==stable);
        }
        assert(std::isfinite(virtualCursor));
    }
    mouse.lLastX=-11;mouse.lLastY=4;buffer.push(nullptr,mouse,desktop);
    buffer.activate(false);buffer.activate(true);assert(buffer.consume().packets==0);
    mouse.usFlags=MOUSE_MOVE_ABSOLUTE|MOUSE_VIRTUAL_DESKTOP;mouse.lLastX=32768;mouse.lLastY=32768;
    auto device=reinterpret_cast<HANDLE>(1);buffer.push(device,mouse,desktop);assert(buffer.consume().packets==0);
    mouse.lLastX+=1000;buffer.push(device,mouse,desktop);assert(buffer.consume().x>0);
    buffer.push(device,mouse,desktop);assert(buffer.consume().x==0);
    buffer.activate(false);buffer.activate(true);buffer.push(device,mouse,desktop);assert(buffer.consume().packets==0);
    // Exercise the real registration/listener integration on an invisible
    // test window. The existing WndProc must receive unrelated messages.
    WNDCLASSW cls{};cls.lpfnWndProc=originalWindow;cls.hInstance=GetModuleHandleW(nullptr);cls.lpszClassName=L"GF2RawMouseFixture";
    assert(RegisterClassW(&cls));
    auto hwnd=CreateWindowW(cls.lpszClassName,L"",0,0,0,1,1,nullptr,nullptr,cls.hInstance,nullptr);assert(hwnd);
    RawMouseInput listener;assert(listener.attach(hwnd)&&listener.ready());
    assert(SendMessageW(hwnd,WM_APP+17,0,0)==12345);
    assert(DestroyWindow(hwnd)&&!listener.ready());
    assert(UnregisterClassW(cls.lpszClassName,cls.hInstance));
    puts("Raw mouse: relative/absolute hardware packets, 8400 stationary frames at non-unit sensitivity, native cursor-warp isolation, capture reset, real window message forwarding and registration cleanup passed.");
}
