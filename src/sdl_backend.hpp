// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace usb {
using Id=uint32_t;
using Joy=void;
struct Guid { uint8_t data[16]; };
struct Device { Id id; std::string key; std::wstring name; };
struct Snapshot {
    bool connected=false;
    int axes=0,buttons=0,hats=0;
    std::array<double,32> axis{};
    std::array<bool,128> button{};
    std::array<uint8_t,16> hat{};
};
inline std::wstring widen(const char* s){
    if(!s||!*s)return L"USB joystick";
    int n=MultiByteToWideChar(CP_UTF8,0,s,-1,nullptr,0);
    if(n<=0)return L"USB joystick";
    std::wstring result(static_cast<size_t>(n),L'\0');
    MultiByteToWideChar(CP_UTF8,0,s,-1,result.data(),n);
    result.resize(static_cast<size_t>(n-1));return result;
}
inline std::string guid_string(Guid g){
    const char* hex="0123456789abcdef";
    std::string s;
    for(auto b:g.data){s+=hex[b>>4];s+=hex[b&15];}
    return s;
}
struct Backend {
    HMODULE lib=nullptr;
    bool own=false,ready=false,v3=false;
    using BInit=bool(*)(uint32_t);using IInit=int(*)(uint32_t);
    BInit init3=nullptr;IInit init2=nullptr;
    void(*quit)(uint32_t)=nullptr;
    Id*(*get3)(int*)=nullptr;int(*count2)()=nullptr;
    void(*free3)(void*)=nullptr;
    const char*(*name3)(Id)=nullptr;const char*(*name2)(int)=nullptr;
    Guid(*guid3)(Id)=nullptr;Guid(*guid2)(int)=nullptr;
    Joy*(*open3)(Id)=nullptr;Joy*(*open2)(int)=nullptr;
    void(*closejoy)(Joy*)=nullptr;void(*update)()=nullptr;
    bool(*connected3)(Joy*)=nullptr;int(*connected2)(Joy*)=nullptr;
    int(*naxes)(Joy*)=nullptr;int(*nbuttons)(Joy*)=nullptr;int(*nhats)(Joy*)=nullptr;
    int16_t(*axis)(Joy*,int)=nullptr;
    bool(*button3)(Joy*,int)=nullptr;uint8_t(*button2)(Joy*,int)=nullptr;
    uint8_t(*hat)(Joy*,int)=nullptr;
    const char*(*error)()=nullptr;
    template<class T> bool load(T& dst,const char* symbol){
        dst=reinterpret_cast<T>(GetProcAddress(lib,symbol));return dst!=nullptr;
    }
    // Prefer the SDL library already loaded by RMG. Otherwise look ONLY
    // next to the emulator executable (never the cwd or arbitrary PATH).
    bool attach_lib(const wchar_t* filename){
        lib=GetModuleHandleW(filename);own=false;
        if(lib)return true;
        std::wstring p(32768,L'\0');DWORD len=GetModuleFileNameW(nullptr,p.data(),static_cast<DWORD>(p.size()));
        if(!len||len>=p.size())return false;
        p.resize(len);size_t slash=p.find_last_of(L"\\/");
        if(slash==std::wstring::npos)return false;
        p.resize(slash+1);p+=filename;
        lib=LoadLibraryExW(p.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        own=lib!=nullptr;return lib!=nullptr;
    }
    void cleanup(){
        if(ready&&quit)quit(0x200);
        ready=false;
        if(own&&lib)FreeLibrary(lib);
        lib=nullptr;own=false;
    }
    bool start(std::wstring& why){
        if(ready)return true;
        for(bool use3:{true,false}){
            if(!attach_lib(use3?L"SDL3.dll":L"SDL2.dll"))continue;
            v3=use3;
            bool ok=load(quit,"SDL_QuitSubSystem")&&load(error,"SDL_GetError");
            if(v3){
                ok=ok&&load(init3,"SDL_InitSubSystem")&&load(get3,"SDL_GetJoysticks")&&load(free3,"SDL_free")&&
                load(name3,"SDL_GetJoystickNameForID")&&load(guid3,"SDL_GetJoystickGUIDForID")&&load(open3,"SDL_OpenJoystick")&&
                load(closejoy,"SDL_CloseJoystick")&&load(update,"SDL_UpdateJoysticks")&&load(connected3,"SDL_JoystickConnected")&&
                load(naxes,"SDL_GetNumJoystickAxes")&&load(nbuttons,"SDL_GetNumJoystickButtons")&&load(nhats,"SDL_GetNumJoystickHats")&&
                load(axis,"SDL_GetJoystickAxis")&&load(button3,"SDL_GetJoystickButton")&&load(hat,"SDL_GetJoystickHat");
            }else{
                ok=ok&&load(init2,"SDL_InitSubSystem")&&load(count2,"SDL_NumJoysticks")&&
                load(name2,"SDL_JoystickNameForIndex")&&load(guid2,"SDL_JoystickGetDeviceGUID")&&load(open2,"SDL_JoystickOpen")&&
                load(closejoy,"SDL_JoystickClose")&&load(update,"SDL_JoystickUpdate")&&load(connected2,"SDL_JoystickGetAttached")&&
                load(naxes,"SDL_JoystickNumAxes")&&load(nbuttons,"SDL_JoystickNumButtons")&&load(nhats,"SDL_JoystickNumHats")&&
                load(axis,"SDL_JoystickGetAxis")&&load(button2,"SDL_JoystickGetButton")&&load(hat,"SDL_JoystickGetHat");
            }
            if(ok&&((v3&&init3(0x200))||(!v3&&init2(0x200)==0))){ready=true;return true;}
            why=ok&&error?widen(error()):L"SDL joystick API is incompatible.";
            cleanup();
        }
        if(why.empty())why=L"SDL3.dll or SDL2.dll was not found beside RMG.";
        return false;
    }
    std::vector<Device> devices(){
        std::vector<Device> result;if(!ready)return result;
        update();
        int n=0;Id* arr=nullptr;
        if(v3){arr=get3(&n);if(!arr)return result;}
        else n=count2();
        std::map<std::string,int> counts;
        for(int i=0;i<n;i++){
            Id id=v3?arr[i]:static_cast<Id>(i);
            std::string key=guid_string(v3?guid3(id):guid2(static_cast<int>(id)));
            int ordinal=++counts[key];
            std::wstring label=widen(v3?name3(id):name2(static_cast<int>(id)))+L"  [#"+std::to_wstring(ordinal)+L"]";
            result.push_back({id,key+":"+std::to_string(ordinal),label});
        }
        if(arr)free3(arr);
        return result;
    }
    Joy* open(Id id){return ready?(v3?open3(id):open2(static_cast<int>(id))):nullptr;}
    Joy* open_key(const std::string& key){
        if(key.empty())return nullptr;
        for(const auto& d:devices())if(d.key==key)return open(d.id);
        return nullptr;
    }
    bool connected(Joy* j){return ready&&j&&(v3?connected3(j):connected2(j)!=0);}
    void close(Joy*& j){if(j&&ready)closejoy(j);j=nullptr;}
    Snapshot poll(Joy* j){
        Snapshot s;
        if(!ready||!j)return s;
        update();
        if(!connected(j))return s;
        s.connected=true;
        s.axes=std::clamp(naxes(j),0,static_cast<int>(s.axis.size()));
        s.buttons=std::clamp(nbuttons(j),0,static_cast<int>(s.button.size()));
        s.hats=std::clamp(nhats(j),0,static_cast<int>(s.hat.size()));
        for(int i=0;i<s.axes;i++){int val=axis(j,i);s.axis[i]=val<0?val/32768.:val/32767.;}
        for(int i=0;i<s.buttons;i++)s.button[i]=v3?button3(j,i):button2(j,i)!=0;
        for(int i=0;i<s.hats;i++)s.hat[i]=hat(j,i);
        return s;
    }
};
}
