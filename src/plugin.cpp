// SPDX-License-Identifier: GPL-2.0-or-later
#define NOMINMAX
#include "gate.hpp"
#include "profile.hpp"
#include "sdl_backend.hpp"
#include "../vendor/m64p_plugin.h"
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <mutex>
#include <sstream>

namespace {
static_assert(sizeof(CONTROL)==16 && sizeof(BUTTONS)==4 && sizeof(CONTROL_INFO)==sizeof(void*), "Unexpected Mupen64Plus controller ABI");
constexpr int VERSION=0x000201,API=0x020100;
using namespace profile;
constexpr wchar_t PluginClass[]=L"N64GateInputConfigV1";
constexpr const wchar_t* buttonNames[BUTTON_COUNT]={L"A",L"B",L"Z",L"Start",L"L",L"R",L"D-up",L"D-down",L"D-left",L"D-right",L"C-up",L"C-down",L"C-left",L"C-right"};
constexpr unsigned buttonBits[BUTTON_COUNT]={7,6,5,4,13,12,3,2,1,0,11,10,9,8};
bool active(Binding b,const usb::Snapshot& s){
    if(!s.connected||!binding_valid(b))return false;
    switch(b.type){
        case Button:return b.index<s.buttons&&s.button[b.index];
        case Hat:return b.index<s.hats&&(s.hat[b.index]&b.dir)!=0;
        case Axis:return b.index<s.axes&&s.axis[b.index]*b.dir>=.55;
        default:return false;
    }
}
std::wstring binding_name(Binding b){
    if(b.type==Button)return L"Button "+std::to_wstring(b.index+1);
    if(b.type==Axis)return L"Axis "+std::to_wstring(b.index+1)+(b.dir>0?L" +":L" -");
    if(b.type==Hat)return L"Hat "+std::to_wstring(b.index+1)+L" "+(b.dir==1?L"Up":b.dir==2?L"Right":b.dir==4?L"Down":L"Left");
    return L"Unbound";
}
bool valid_axes(const Config& c,const usb::Snapshot& s){
    return s.connected&&c.x>=0&&c.y>=0&&c.x!=c.y&&c.x<s.axes&&c.y<s.axes;
}
gate::Pt raw(const Config& c,const usb::Snapshot& s){
    return valid_axes(c,s)?gate::Pt{s.axis[c.x],s.axis[c.y]}:gate::Pt{};
}
gate::Gate compile_gate(Config& c){
    gate::Gate g;
    std::string err;
    if(c.calibrated&&!gate::build(c.points,c.cardinal,c.diagonal,g,err))c.calibrated=false;
    return g;
}
gate::Pt output(const Config& c,const gate::Gate& g,const usb::Snapshot& s){
    if(!valid_axes(c,s))return {};
    auto p=raw(c,s);
    if(c.enabled&&g.valid)return gate::warp(p,g,c.deadzone/100.);
    return gate::baseline(p,c.cardinal,g.valid,g);
}
std::filesystem::path config_path(){
    std::wstring p(32768,L'\0');
    DWORD len=GetEnvironmentVariableW(L"LOCALAPPDATA",p.data(),static_cast<DWORD>(p.size()));
    if(!len||len>=p.size())return {};
    p.resize(len);
    return std::filesystem::path(p)/L"N64GateInput"/L"controller.cfg";
}
Config load_config(){
    Config c;auto path=config_path();
    if(path.empty())return {};
    std::ifstream in(path);
    if(!profile::read(in,c))return {};
    compile_gate(c);return c;
}
bool save_config(const Config& c){
    auto p=config_path();if(p.empty())return false;
    std::error_code ec;std::filesystem::create_directories(p.parent_path(),ec);if(ec)return false;
    auto tmp=p;tmp+=L".tmp";
    {
        std::ofstream out(tmp,std::ios::trunc);
        profile::write(out,c);
        out.flush();if(!out){out.close();DeleteFileW(tmp.c_str());return false;}
    }
    if(!MoveFileExW(tmp.c_str(),p.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)){
        DeleteFileW(tmp.c_str());return false;
    }
    return true;
}
usb::Backend backend;
usb::Joy* controller=nullptr;
Config config;
gate::Gate compiled;
CONTROL* coreControls=nullptr;
bool initialized=false;
std::mutex lock;
std::atomic_bool configuring=false;
void* logContext=nullptr;
void(*logCallback)(void*,int,const char*)=nullptr;
void log(int level,const char* message){if(logCallback)logCallback(logContext,level,message);}
void update_presence(){
    if(!coreControls)return;
    for(int i=0;i<4;i++){
        coreControls[i].Present=(i==0&&backend.connected(controller))?1:0;
        coreControls[i].RawData=0;
        coreControls[i].Plugin=PLUGIN_NONE;
        coreControls[i].Type=CONT_TYPE_STANDARD;
    }
}
void reopen(){
    backend.close(controller);
    controller=backend.open_key(config.device);
    update_presence();
}

enum Id { DeviceBox=100,Refresh,AxisX,AxisY,StartCal,Capture,Cardinal,Diagonal,Deadzone,Enable,Save,Cancel,GateStyle,BindFirst=200 };
struct Window {
    Config draft;
    gate::Gate g;
    usb::Joy* joy=nullptr;
    std::vector<usb::Device> devices;
    usb::Snapshot snap,prev;
    gate::Points pending{};
    gate::Pt rawValue{},outputValue{};
    int calStep=-1,learn=-1,dpi=96;
    int customCardinal=85,customDiagonal=60;
    bool saved=false,mappingControls=false;
    HWND hwnd=nullptr,deviceBox=nullptr,xBox=nullptr,yBox=nullptr,cardinalBox=nullptr,diagonalBox=nullptr,deadzoneBox=nullptr;
    HWND status=nullptr,calStatus=nullptr,startButton=nullptr,captureButton=nullptr,enabledBox=nullptr,values=nullptr,deviceStatus=nullptr;
    HWND gateBox=nullptr,targetNote=nullptr;
    std::array<HWND,BUTTON_COUNT> buttons{};
    HFONT font=nullptr,heading=nullptr;
    HINSTANCE module=nullptr;
    Window(Config c):draft(std::move(c)),g(compile_gate(draft)){
        if(draft.style==gate::Style::Custom){customCardinal=draft.cardinal;customDiagonal=draft.diagonal;}
    }
    ~Window(){backend.close(joy);if(font)DeleteObject(font);if(heading)DeleteObject(heading);}
    int s(int x)const{return MulDiv(x,dpi,96);}
    HWND add(const wchar_t* cls,const wchar_t* label,DWORD style,int x,int y,int w,int h,int id=0,DWORD ex=0,HFONT f=nullptr){
        HWND control=CreateWindowExW(ex,cls,label,WS_CHILD|WS_VISIBLE|style,s(x),s(y),s(w),s(h),hwnd,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),module,nullptr);
        if(control)SendMessageW(control,WM_SETFONT,reinterpret_cast<WPARAM>(f?f:font),TRUE);
        return control;
    }
    HWND label(const wchar_t* txt,int x,int y,int w,int h=24,bool title=false){
        return add(L"STATIC",txt,SS_LEFT,x,y,w,h,0,0,title?heading:font);
    }
    HWND button(const wchar_t* txt,int x,int y,int w,int h,int id,DWORD extra=0){
        return add(L"BUTTON",txt,BS_PUSHBUTTON|WS_TABSTOP|extra,x,y,w,h,id);
    }
    HWND combo(int x,int y,int w,int id){
        return add(L"COMBOBOX",L"",CBS_DROPDOWNLIST|WS_VSCROLL|WS_TABSTOP,x,y,w,240,id);
    }
    HWND edit(int val,int x,int y,int w,int id){
        return add(L"EDIT",std::to_wstring(val).c_str(),ES_NUMBER|ES_AUTOHSCROLL|WS_TABSTOP,x,y,w,26,id,WS_EX_CLIENTEDGE);
    }
    void set(HWND h,const std::wstring& text){if(h)SetWindowTextW(h,text.c_str());}
    void say(const std::wstring& text){set(status,text);}
    void setup(){
        font=CreateFontW(-s(15),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        heading=CreateFontW(-s(17),0,0,0,FW_SEMIBOLD,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        label(L"N64 Gate Input",20,14,300,26,true);
        label(L"USB controller",20,48,130);
        deviceBox=combo(145,45,535,DeviceBox);
        button(L"Refresh",695,44,90,29,Refresh);
        deviceStatus=label(L"",20,81,850,24);
        label(L"Horizontal axis",20,108,114);xBox=combo(132,105,178,AxisX);
        label(L"Vertical axis",328,108,95);yBox=combo(430,105,178,AxisY);
        label(L"N64 button mapping",20,151,400,25,true);
        label(L"Click a binding, then press the input. Shift+click clears.",20,177,430,22);
        for(int i=0;i<BUTTON_COUNT;i++){
            int col=i/7,row=i%7,x=20+col*220,y=208+row*29;
            label(buttonNames[i],x,y+4,78);
            buttons[i]=button(L"Unbound",x+78,y,130,26,BindFirst+i);
        }
        label(L"Stick preview",470,151,400,25,true);
        label(L"Physical (normalized)",470,180,195,25);
        label(L"N64 output (units)",670,180,195,25);
        values=label(L"",470,409,410,24);
        label(L"Gate calibration",20,425,300,25,true);
        startButton=button(L"Start calibration",20,454,148,30,StartCal);
        captureButton=button(L"Capture / F8",178,454,130,30,Capture);
        calStatus=label(L"",320,457,570,38);
        label(L"Gate style",20,504,74);
        gateBox=combo(94,500,196,GateStyle);
        for(const wchar_t* item:{L"OEM (Mimi)",L"Hori Pad Mini (Mimi)",L"Custom"})
            SendMessageW(gateBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(item));
        SendMessageW(gateBox,CB_SETCURSEL,static_cast<int>(draft.style),0);
        label(L"Cardinal",305,504,67);
        cardinalBox=edit(draft.cardinal,373,500,51,Cardinal);
        label(L"Diagonal",439,504,68);
        diagonalBox=edit(draft.diagonal,508,500,51,Diagonal);
        label(L"Deadzone %",575,504,89);
        deadzoneBox=edit(draft.deadzone,665,500,50,Deadzone);
        enabledBox=add(L"BUTTON",L"Enable correction",BS_AUTOCHECKBOX|WS_TABSTOP,731,501,156,26,Enable);
        SendMessageW(enabledBox,BM_SETCHECK,draft.enabled?BST_CHECKED:BST_UNCHECKED,0);
        targetNote=label(L"",20,535,870,24);
        show_style();
        status=label(L"",20,566,850,37);
        button(L"Save",688,608,92,32,Save,BS_DEFPUSHBUTTON);
        button(L"Cancel",792,608,92,32,Cancel);
        refresh();
        update_cal_text();
        SetTimer(hwnd,1,33,nullptr);
    }
    void invalidate_calibration(){
        draft.calibrated=false;draft.points={};g=gate::Gate{};calStep=-1;update_cal_text();
    }
    void refresh(){
        backend.close(joy);
        devices=backend.devices();
        mappingControls=true;
        SendMessageW(deviceBox,CB_RESETCONTENT,0,0);
        int selected=-1;
        for(size_t i=0;i<devices.size();i++){
            SendMessageW(deviceBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(devices[i].name.c_str()));
            if(devices[i].key==draft.device)selected=static_cast<int>(i);
        }
        if(selected<0&&draft.device.empty()&&!devices.empty())selected=0;
        SendMessageW(deviceBox,CB_SETCURSEL,selected,0);
        mappingControls=false;
        if(selected>=0)select_device(selected);
        else{
            snap={};fill_axes();
            set(deviceStatus,devices.empty()?L"No SDL joystick detected. Connect your adapter and click Refresh.":L"Saved controller not connected. Select a device.");
            say(L"Select your controller before calibrating.");
        }
    }
    void select_device(int selected){
        if(selected<0||selected>=static_cast<int>(devices.size()))return;
        auto d=devices[static_cast<size_t>(selected)];
        if(draft.device!=d.key){
            draft.device=d.key;draft.x=0;draft.y=1;draft.bindings={};
            invalidate_calibration();
        }
        backend.close(joy);joy=backend.open(d.id);snap=backend.poll(joy);prev=snap;
        learn=-1;
        fill_axes();show_bindings();
        if(snap.connected){
            set(deviceStatus,std::to_wstring(snap.axes)+L" axes  |  "+std::to_wstring(snap.buttons)+L" buttons  |  "+std::to_wstring(snap.hats)+L" hats  |  "+(backend.v3?L"SDL3":L"SDL2"));
            say(L"Verify the axes in the preview, then map buttons and calibrate.");
        }else{
            set(deviceStatus,L"Could not open the selected joystick.");
            say(L"Check the connection and click Refresh.");
        }
    }
    void fill_axes(){
        mappingControls=true;
        SendMessageW(xBox,CB_RESETCONTENT,0,0);SendMessageW(yBox,CB_RESETCONTENT,0,0);
        for(int i=0;i<snap.axes;i++){
            auto item=L"Axis "+std::to_wstring(i+1);
            SendMessageW(xBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(item.c_str()));
            SendMessageW(yBox,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(item.c_str()));
        }
        if(draft.x<snap.axes)SendMessageW(xBox,CB_SETCURSEL,draft.x,0);
        if(draft.y<snap.axes)SendMessageW(yBox,CB_SETCURSEL,draft.y,0);
        mappingControls=false;
    }
    void show_bindings(){
        for(int i=0;i<BUTTON_COUNT;i++)set(buttons[i],i==learn?L"Press input...":binding_name(draft.bindings[i]));
    }
    Binding detect()const{
        if(!snap.connected||!prev.connected)return {};
        for(int i=0;i<snap.buttons;i++)if(snap.button[i]&&!prev.button[i])return {Button,i,0};
        for(int i=0;i<snap.hats;i++)for(int bit:{1,2,4,8})
            if((snap.hat[i]&bit)&&!(prev.hat[i]&bit))return {Hat,i,bit};
        for(int i=0;i<snap.axes;i++)if(i!=draft.x&&i!=draft.y)
            for(int dir:{1,-1})if(snap.axis[i]*dir>=.60&&prev.axis[i]*dir<.60)return {Axis,i,dir};
        return {};
    }
    void begin_learn(int index){
        if(!snap.connected){say(L"Select a connected controller first.");return;}
        if(calStep>=0){say(L"Finish or cancel calibration before learning buttons.");return;}
        if(GetKeyState(VK_SHIFT)&0x8000){draft.bindings[index]={};learn=-1;show_bindings();return;}
        learn=learn==index?-1:index;prev=backend.poll(joy);
        show_bindings();
        say(learn>=0?L"Release other controls, then press the requested physical button or D-pad direction.":L"Binding cancelled.");
    }
    void show_style(){
        bool custom=draft.style==gate::Style::Custom;
        EnableWindow(cardinalBox,custom);EnableWindow(diagonalBox,custom);
        if(draft.style==gate::Style::Oem)set(targetNote,L"Mimi OEM reference: 85 cardinal / 70 per diagonal axis. Preset values are fixed.");
        else if(draft.style==gate::Style::Hori)set(targetNote,L"Mimi Hori Pad Mini reference: 100 cardinal / 75 per diagonal axis. Preset values are fixed.");
        else set(targetNote,L"Custom target in N64 stick units. Select OEM or Hori Pad Mini to match Mimi.");
    }
    void select_style(int selected){
        if(!gate::valid_style(selected)||static_cast<int>(draft.style)==selected)return;
        if(draft.style==gate::Style::Custom){
            read_targets();customCardinal=draft.cardinal;customDiagonal=draft.diagonal;
        }
        draft.style=static_cast<gate::Style>(selected);
        auto t=draft.style==gate::Style::Custom?gate::Target{customCardinal,customDiagonal}:gate::preset(draft.style);
        draft.cardinal=t.cardinal;draft.diagonal=t.diagonal;
        set(cardinalBox,std::to_wstring(draft.cardinal));set(diagonalBox,std::to_wstring(draft.diagonal));
        g=compile_gate(draft);
        show_style();update_cal_text();
        say(draft.calibrated?L"Gate style updated. Existing calibration retained. Click Save to apply.":L"Gate style selected. Calibrate your physical stick if needed.");
        if(joy)tick();else{
            RECT area{s(470),s(205),s(865),s(402)};
            InvalidateRect(hwnd,&area,FALSE);
        }
    }
    bool read_targets(){
        auto val=[](HWND h,int& number){
            wchar_t buf[16]={};int count=GetWindowTextW(h,buf,16);
            if(count<1||count>3)return false;
            for(int i=0;i<count;i++)if(buf[i]<L'0'||buf[i]>L'9')return false;
            number=std::wcstol(buf,nullptr,10);return true;
        };
        Config test=draft;
        if(test.style==gate::Style::Custom){
            if(!val(cardinalBox,test.cardinal)||!val(diagonalBox,test.diagonal))return false;
        }else{
            auto t=gate::preset(test.style);test.cardinal=t.cardinal;test.diagonal=t.diagonal;
        }
        if(!val(deadzoneBox,test.deadzone)||!valid_settings(test))return false;
        test.enabled=SendMessageW(enabledBox,BM_GETCHECK,0,0)==BST_CHECKED;
        if(test.cardinal!=draft.cardinal||test.diagonal!=draft.diagonal||test.deadzone!=draft.deadzone||test.enabled!=draft.enabled){
            draft=std::move(test);g=compile_gate(draft);
        }
        return true;
    }
    void update_cal_text(){
        set(startButton,calStep>=0?L"Cancel calibration":L"Start calibration");
        if(captureButton)EnableWindow(captureButton,calStep>=0);
        if(calStep>=0)set(calStatus,L" "+std::to_wstring(calStep+1)+L"/9: hold "+gate::labels[calStep]+L", then capture.");
        else set(calStatus,draft.calibrated?L"Valid calibration. Save to retain changes.":L"No valid calibration. Complete all nine captures.");
    }
    void start_calibration(){
        if(calStep>=0){calStep=-1;update_cal_text();say(L"Calibration cancelled. Previous measurements retained.");return;}
        snap=backend.poll(joy);
        if(!valid_axes(draft,snap)){say(L"Select two distinct, working physical stick axes.");return;}
        if(!read_targets()){say(L"Enter valid target values before calibration.");return;}
        learn=-1;show_bindings();calStep=0;pending={};update_cal_text();
        say(L"Release the stick. Use Capture or F8 to record each position.");
    }
    void capture(){
        if(calStep<0)return;
        snap=backend.poll(joy);
        if(!valid_axes(draft,snap)){say(L"Controller disconnected or axes invalid. Reconnect and restart calibration.");return;}
        auto p=raw(draft,snap);
        if(calStep==0&&std::max(std::abs(p.x),std::abs(p.y))>.35){say(L"Center rejected: release the stick completely.");return;}
        if(calStep>0&&gate::length(p-pending[0])<.10){say(L"Capture rejected: hold the requested notch fully.");return;}
        pending[calStep]=p;calStep++;
        if(calStep<9){update_cal_text();say(L"Captured. Hold the next requested notch.");return;}
        if(!read_targets()){calStep=0;update_cal_text();say(L"Invalid target settings. Correct them and recapture.");return;}
        gate::Gate candidate;std::string error;
        if(!gate::build(pending,draft.cardinal,draft.diagonal,candidate,error)){
            calStep=0;update_cal_text();say(usb::widen(error.c_str())+L" Start again from center.");return;
        }
        draft.points=pending;draft.calibrated=true;g=candidate;calStep=-1;
        update_cal_text();say(L"Calibration complete. Verify the preview, then click Save.");
    }
    void tick(){
        if(!joy)return;
        snap=backend.poll(joy);
        if(!snap.connected){rawValue={};outputValue={};set(deviceStatus,L"Controller disconnected. Click Refresh to reconnect.");}
        else{
            if(learn>=0){
                auto b=detect();
                if(b.type!=None){
                    int index=learn;
                    for(int i=0;i<BUTTON_COUNT;i++)if(i!=index && draft.bindings[i].type==b.type && draft.bindings[i].index==b.index && draft.bindings[i].dir==b.dir){
                        draft.bindings[i]={}; // One identical physical control per N64 button.
                    }
                    draft.bindings[index]=b;learn=-1;show_bindings();
                    say(std::wstring(buttonNames[index])+L" mapped to "+binding_name(b)+L".");
                }
            }
            read_targets();
            rawValue=raw(draft,snap);outputValue=output(draft,g,snap);
        }
        prev=snap;
        wchar_t line[150];
        swprintf(line,150,L"X %.3f   Y %.3f        X %d   Y %d",rawValue.x,rawValue.y,gate::quantize(outputValue.x),gate::quantize(outputValue.y));
        set(values,line);
        RECT area{s(470),s(205),s(865),s(402)};
        InvalidateRect(hwnd,&area,FALSE);
    }
    void plot(HDC dc,int x,int y,int size,gate::Pt p,bool corrected){
        RECT rect{s(x),s(y),s(x+size),s(y+size)};
        FillRect(dc,&rect,GetSysColorBrush(COLOR_WINDOW));
        FrameRect(dc,&rect,GetSysColorBrush(COLOR_3DSHADOW));
        int cx=s(x+size/2),cy=s(y+size/2),r=s(size/2-13);
        auto coord=[&](gate::Pt v){return POINT{cx+static_cast<LONG>(std::lround(v.x*r)),cy-static_cast<LONG>(std::lround(v.y*r))};};
        HPEN axisPen=CreatePen(PS_SOLID,1,RGB(210,214,217));
        HGDIOBJ oldPen=SelectObject(dc,axisPen);
        MoveToEx(dc,cx-r,cy,nullptr);LineTo(dc,cx+r,cy);MoveToEx(dc,cx,cy-r,nullptr);LineTo(dc,cx,cy+r);
        SelectObject(dc,oldPen);DeleteObject(axisPen);
        std::array<POINT,8> edge{};
        if(corrected){
            const auto verts=gate::target_vertices(draft.cardinal/127.,draft.diagonal/127.);
            for(int i=0;i<8;i++)edge[i]=coord(verts[i]);
            p=p*(1./127.);
        }else{
            // Display raw coordinates conventionally (positive SDL Y down).
            if(g.valid)for(int i=0;i<8;i++){auto q=g.measured[i]+g.center;edge[i]=coord({q.x,-q.y});}
            else for(int i=0;i<8;i++){double a=gate::pi/2-i*gate::pi/4;edge[i]=coord({std::cos(a),std::sin(a)});}
            p.y=-p.y;
        }
        HPEN pen=CreatePen(PS_SOLID,s(1),corrected?RGB(25,140,93):RGB(91,105,125));
        oldPen=SelectObject(dc,pen);
        HGDIOBJ oldBrush=SelectObject(dc,GetStockObject(NULL_BRUSH));
        Polygon(dc,edge.data(),8);
        SelectObject(dc,oldBrush);SelectObject(dc,oldPen);DeleteObject(pen);
        auto point=coord({std::clamp(p.x,-1.,1.),std::clamp(p.y,-1.,1.)});
        HBRUSH dot=CreateSolidBrush(corrected?RGB(16,150,88):RGB(37,99,235));
        oldBrush=SelectObject(dc,dot);oldPen=SelectObject(dc,GetStockObject(NULL_PEN));
        Ellipse(dc,point.x-s(5),point.y-s(5),point.x+s(5),point.y+s(5));
        SelectObject(dc,oldBrush);SelectObject(dc,oldPen);DeleteObject(dot);
    }
    void paint(){
        PAINTSTRUCT ps;HDC dc=BeginPaint(hwnd,&ps);
        plot(dc,470,205,190,rawValue,false);plot(dc,670,205,190,outputValue,true);
        EndPaint(hwnd,&ps);
    }
    void save(){
        snap=backend.poll(joy);
        if(calStep>=0){say(L"Finish or cancel the current calibration.");return;}
        if(!valid_axes(draft,snap)){say(L"Select a connected joystick and two distinct axes.");return;}
        if(!read_targets()){say(L"Invalid target: cardinal 10-127; diagonal > half cardinal and < cardinal; deadzone 0-20%.");return;}
        if(draft.enabled&&!draft.calibrated){
            if(MessageBoxW(hwnd,L"No valid gate calibration exists yet. Save without correction?",L"N64 Gate Input",MB_YESNO|MB_ICONQUESTION)!=IDYES)return;
        }
        if(!save_config(draft)){MessageBoxW(hwnd,L"Could not save controller.cfg in Local AppData.",L"Save failed",MB_OK|MB_ICONERROR);return;}
        saved=true;DestroyWindow(hwnd);
    }
    LRESULT command(WPARAM w){
        int id=LOWORD(w),event=HIWORD(w);
        if(id>=BindFirst&&id<BindFirst+BUTTON_COUNT&&event==BN_CLICKED){begin_learn(id-BindFirst);return 0;}
        if(id==GateStyle&&event==CBN_SELCHANGE){select_style(static_cast<int>(SendMessageW(gateBox,CB_GETCURSEL,0,0)));return 0;}
        if(id==DeviceBox&&event==CBN_SELCHANGE&&!mappingControls){select_device(static_cast<int>(SendMessageW(deviceBox,CB_GETCURSEL,0,0)));return 0;}
        if((id==AxisX||id==AxisY)&&event==CBN_SELCHANGE&&!mappingControls){
            int selected=static_cast<int>(SendMessageW(id==AxisX?xBox:yBox,CB_GETCURSEL,0,0));if(selected<0)return 0;
            int& val=id==AxisX?draft.x:draft.y;
            if(val!=selected){
                val=selected;
                for(auto& b:draft.bindings)if(b.type==Axis&&(b.index==draft.x||b.index==draft.y))b={};
                learn=-1;show_bindings();invalidate_calibration();say(L"Physical axis changed; recalibrate the gate.");
            }
            return 0;
        }
        if(event!=BN_CLICKED)return 0;
        switch(id){
            case Refresh:refresh();break;
            case StartCal:start_calibration();break;
            case Capture:capture();break;
            case Save:save();break;
            case Cancel:DestroyWindow(hwnd);break;
            case Enable:read_targets();break;
        }
        return 0;
    }
    static LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM wp,LPARAM lp){
        auto* self=reinterpret_cast<Window*>(GetWindowLongPtrW(w,GWLP_USERDATA));
        if(msg==WM_NCCREATE){
            self=static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            self->hwnd=w;SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(self));
        }
        if(!self)return DefWindowProcW(w,msg,wp,lp);
        switch(msg){
            case WM_CREATE:self->setup();return 0;
            case WM_COMMAND:return self->command(wp);
            case WM_TIMER:self->tick();return 0;
            case WM_PAINT:self->paint();return 0;
            case WM_CLOSE:DestroyWindow(w);return 0;
            case WM_DESTROY:KillTimer(w,1);return 0;
        }
        return DefWindowProcW(w,msg,wp,lp);
    }
    bool run(){
        HMODULE h=nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,reinterpret_cast<LPCWSTR>(&Window::proc),&h);
        module=h;
        HWND owner=GetActiveWindow();
        auto getDpi=reinterpret_cast<UINT(WINAPI*)(HWND)>(GetProcAddress(GetModuleHandleW(L"user32.dll"),"GetDpiForWindow"));
        if(getDpi&&owner){unsigned n=getDpi(owner);if(n)dpi=static_cast<int>(n);}
        WNDCLASSEXW cls{};cls.cbSize=sizeof(cls);cls.lpfnWndProc=proc;cls.hInstance=module;cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
        cls.hbrBackground=GetSysColorBrush(COLOR_BTNFACE);cls.lpszClassName=PluginClass;
        if(!RegisterClassExW(&cls)&&GetLastError()!=ERROR_CLASS_ALREADY_EXISTS)return false;
        DWORD style=WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX;
        RECT rect{0,0,s(904),s(655)};
        auto adjust=reinterpret_cast<BOOL(WINAPI*)(LPRECT,DWORD,BOOL,DWORD,UINT)>(GetProcAddress(GetModuleHandleW(L"user32.dll"),"AdjustWindowRectExForDpi"));
        if(adjust)adjust(&rect,style,FALSE,WS_EX_DLGMODALFRAME,dpi);else AdjustWindowRectEx(&rect,style,FALSE,WS_EX_DLGMODALFRAME);
        RECT work{};SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
        int w=rect.right-rect.left,hgt=rect.bottom-rect.top;
        int x=work.left+std::max(0L,(work.right-work.left-w)/2),y=work.top+std::max(0L,(work.bottom-work.top-hgt)/2);
        hwnd=CreateWindowExW(WS_EX_DLGMODALFRAME,PluginClass,L"N64 Gate Input - Controller Configuration",style,x,y,w,hgt,owner,nullptr,module,this);
        if(!hwnd){UnregisterClassW(PluginClass,module);return false;}
        bool ownerEnabled=owner&&IsWindowEnabled(owner);if(ownerEnabled)EnableWindow(owner,FALSE);
        ShowWindow(hwnd,SW_SHOW);UpdateWindow(hwnd);SetForegroundWindow(hwnd);
        MSG msg{};
        while(IsWindow(hwnd)){
            int rc=GetMessageW(&msg,nullptr,0,0);
            if(rc<=0){if(rc==0)PostQuitMessage(static_cast<int>(msg.wParam));if(IsWindow(hwnd))DestroyWindow(hwnd);break;}
            if(msg.message==WM_KEYUP&&msg.wParam==VK_F8&&(msg.hwnd==hwnd||IsChild(hwnd,msg.hwnd))){capture();continue;}
            if(msg.message==WM_KEYDOWN&&msg.wParam==VK_ESCAPE&&(msg.hwnd==hwnd||IsChild(hwnd,msg.hwnd))){DestroyWindow(hwnd);continue;}
            if(!IsDialogMessageW(hwnd,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}
        }
        if(ownerEnabled&&IsWindow(owner)){EnableWindow(owner,TRUE);SetActiveWindow(owner);}
        UnregisterClassW(PluginClass,module);return true;
    }
};
}

extern "C" {
EXPORT m64p_error CALL PluginGetVersion(m64p_plugin_type* type,int* version,int* api,const char** name,int* caps){
    if(type)*type=M64PLUGIN_INPUT;if(version)*version=VERSION;if(api)*api=API;
    if(name)*name="N64 Gate Input";if(caps)*caps=0;return M64ERR_SUCCESS;
}
EXPORT m64p_error CALL PluginStartup(m64p_dynlib_handle,void* context,void(*debug)(void*,int,const char*)){
    std::lock_guard<std::mutex> guard(lock);
    if(initialized)return M64ERR_ALREADY_INIT;
    logContext=context;logCallback=debug;initialized=true;
    std::wstring why;
    if(!backend.start(why))log(M64MSG_WARNING,"N64 Gate Input: SDL initialization unavailable. Open configuration for details.");
    config=load_config();compiled=compile_gate(config);return M64ERR_SUCCESS;
}
EXPORT m64p_error CALL PluginShutdown(){
    std::lock_guard<std::mutex> guard(lock);
    if(!initialized)return M64ERR_NOT_INIT;
    backend.close(controller);coreControls=nullptr;backend.cleanup();
    initialized=false;logCallback=nullptr;logContext=nullptr;return M64ERR_SUCCESS;
}
EXPORT m64p_error CALL PluginConfig(void*){
    // RMG passes a QWidget pointer, not HWND. The native window discovers
    // its own Win32 owner and never casts/dereferences that pointer.
    Config copy;
    {
        std::lock_guard<std::mutex> guard(lock);
        if(!initialized)return M64ERR_NOT_INIT;
        if(configuring.exchange(true))return M64ERR_INVALID_STATE;
        std::wstring why;
        if(!backend.start(why)){configuring=false;MessageBoxW(nullptr,why.c_str(),L"N64 Gate Input",MB_OK|MB_ICONERROR);return M64ERR_SUCCESS;}
        copy=config;
    }
    m64p_error result=M64ERR_SUCCESS;
    try{
        Window win(copy);
        if(!win.run())result=M64ERR_SYSTEM_FAIL;
        if(win.saved){
            std::lock_guard<std::mutex> guard(lock);config=win.draft;compiled=compile_gate(config);reopen();
        }
    }catch(...){result=M64ERR_INTERNAL;}
    configuring=false;return result;
}
EXPORT void CALL InitiateControllers(CONTROL_INFO info){
    std::lock_guard<std::mutex> guard(lock);coreControls=info.Controls;
    if(initialized)reopen();else update_presence();
}
EXPORT int CALL RomOpen(){
    std::lock_guard<std::mutex> guard(lock);
    if(initialized&&!backend.connected(controller))reopen();
    return 1;
}
EXPORT void CALL RomClosed(){
    std::lock_guard<std::mutex> guard(lock);backend.close(controller);coreControls=nullptr;
}
EXPORT void CALL GetKeys(int control,BUTTONS* keys){
    if(!keys)return;keys->Value=0;
    if(control!=0||configuring)return;
    std::lock_guard<std::mutex> guard(lock);
    if(!initialized||configuring)return;
    auto snap=backend.poll(controller);
    if(!snap.connected)return;
    for(int i=0;i<BUTTON_COUNT;i++)if(active(config.bindings[i],snap))keys->Value|=(1u<<buttonBits[i]);
    auto p=output(config,compiled,snap);
    keys->X_AXIS=gate::quantize(p.x);keys->Y_AXIS=gate::quantize(p.y);
}
EXPORT void CALL ControllerCommand(int,unsigned char*){}
EXPORT void CALL ReadController(int,unsigned char*){}
EXPORT void CALL SDL_KeyDown(int,int){}
EXPORT void CALL SDL_KeyUp(int,int){}
}
