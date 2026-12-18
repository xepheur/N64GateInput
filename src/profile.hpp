// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "gate.hpp"
#include <array>
#include <iomanip>
#include <istream>
#include <ostream>
#include <string>

namespace profile {
inline constexpr int BUTTON_COUNT=14;
enum Kind {None,Button,Hat,Axis};
struct Binding {int type=0,index=0,dir=0;};
struct Config {
    std::string device;
    int x=0,y=1,cardinal=gate::preset(gate::Style::Oem).cardinal,diagonal=gate::preset(gate::Style::Oem).diagonal,deadzone=0;
    bool enabled=true,calibrated=false;
    gate::Style style=gate::Style::Oem;
    gate::Points points{};
    std::array<Binding,BUTTON_COUNT> bindings{};
};
inline bool binding_valid(Binding b){
    return (b.type==None)||(b.type==Button&&b.index>=0&&b.index<128)||
        (b.type==Hat&&b.index>=0&&b.index<16&&(b.dir==1||b.dir==2||b.dir==4||b.dir==8))||
        (b.type==Axis&&b.index>=0&&b.index<32&&(b.dir==-1||b.dir==1));
}
inline bool valid_device(const std::string& s){
    if(s=="-")return true;
    if(s.size()<34||s.size()>40||s[32]!=':')return false;
    for(size_t i=0;i<32;i++)if(!((s[i]>='0'&&s[i]<='9')||(s[i]>='a'&&s[i]<='f')))return false;
    for(size_t i=33;i<s.size();i++)if(s[i]<'0'||s[i]>'9')return false;
    return true;
}
inline bool valid_settings(const Config& c){
    return c.x>=0&&c.x<32&&c.y>=0&&c.y<32&&c.x!=c.y&&c.cardinal>=10&&c.cardinal<=127&&
        c.diagonal>c.cardinal*.5&&c.diagonal<c.cardinal&&c.deadzone>=0&&c.deadzone<=20&&
        gate::valid_style(static_cast<int>(c.style))&&gate::matches_style(c.style,c.cardinal,c.diagonal);
}
// Original v1 configuration body is unchanged. The optional gate_style suffix
// is ignored by v0.1.0, and files without it retain their original target.
inline bool read(std::istream& in,Config& result){
    Config c;
    int version=0,on=0,cal=0;std::string magic;
    if(!(in>>magic>>version)||magic!="N64GateInput"||version!=1)return false;
    if(!(in>>c.device>>c.x>>c.y>>c.cardinal>>c.diagonal>>c.deadzone>>on>>cal)||!valid_device(c.device))return false;
    c.style=gate::infer_style(c.cardinal,c.diagonal);
    if(!valid_settings(c))return false;
    if(c.device=="-")c.device.clear();
    c.enabled=on!=0;c.calibrated=cal!=0;
    for(auto& p:c.points)if(!(in>>p.x>>p.y))return false;
    for(auto& b:c.bindings)if(!(in>>b.type>>b.index>>b.dir)||!binding_valid(b))return false;
    std::string key;int style=0;
    if(in>>key>>style && key=="gate_style" && gate::valid_style(style) &&
        gate::matches_style(static_cast<gate::Style>(style),c.cardinal,c.diagonal))
        c.style=static_cast<gate::Style>(style);
    result=c;return true;
}
inline void write(std::ostream& out,const Config& c){
    out<<"N64GateInput 1\n"<<(c.device.empty()?"-":c.device)<<"\n"<<c.x<<" "<<c.y<<" "<<c.cardinal<<" "<<c.diagonal<<" "<<c.deadzone<<" "<<c.enabled<<" "<<c.calibrated<<"\n";
    out<<std::setprecision(17);
    for(auto a:c.points)out<<a.x<<" "<<a.y<<"\n";
    for(auto b:c.bindings)out<<b.type<<" "<<b.index<<" "<<b.dir<<"\n";
    out<<"gate_style "<<static_cast<int>(c.style)<<"\n";
}
}
