// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <string>

namespace gate {
struct Pt { double x=0,y=0; };
inline Pt operator+(Pt a,Pt b){return {a.x+b.x,a.y+b.y};}
inline Pt operator-(Pt a,Pt b){return {a.x-b.x,a.y-b.y};}
inline Pt operator*(Pt a,double s){return {a.x*s,a.y*s};}
inline double cross(Pt a,Pt b){return a.x*b.y-a.y*b.x;}
inline double dot(Pt a,Pt b){return a.x*b.x+a.y*b.y;}
inline double length(Pt a){return std::hypot(a.x,a.y);}
inline constexpr double pi=3.14159265358979323846;
inline constexpr double eps=1e-9;
using Points=std::array<Pt,9>;
// Reference target magnitudes from wermipls/mimi src/range_test.c:
// OEM 85/70, Hori Pad Mini 100/75. Coordinates are signed N64 units.
enum class Style : int { Oem=0, Hori=1, Custom=2 };
struct Target { int cardinal,diagonal; };
inline constexpr Target preset(Style style){
    return style==Style::Oem?Target{85,70}:style==Style::Hori?Target{100,75}:Target{85,60};
}
inline constexpr Style infer_style(int c,int d){
    return c==85&&d==70?Style::Oem:c==100&&d==75?Style::Hori:Style::Custom;
}
inline constexpr bool valid_style(int n){return n>=0&&n<=2;}
inline constexpr bool matches_style(Style style,int c,int d){
    return style==Style::Custom||(preset(style).cardinal==c&&preset(style).diagonal==d);
}
inline std::array<Pt,8> target_vertices(double c,double d){
    return {Pt{0,c},Pt{d,d},Pt{c,0},Pt{d,-d},Pt{0,-c},Pt{-d,-d},Pt{-c,0},Pt{-d,d}};
}
inline constexpr const wchar_t* labels[9]={L"Center (released)",L"Up",L"Up-right",L"Right",L"Down-right",L"Down",L"Down-left",L"Left",L"Up-left"};
struct Gate {
    Pt center{};
    std::array<Pt,8> measured{},target{};
    std::array<double,8> determinants{};
    double sx=1, sy=-1;
    bool valid=false;
};

// Same triangle-coordinate mapping as the Python prototype. The target
// is expressed directly in N64 units: +Y is up, +X is right.
inline bool build(const Points& points,double cardinal,double diagonal,Gate& out,std::string& err) {
    out=Gate{};
    for(auto p:points) {
        if(!std::isfinite(p.x)||!std::isfinite(p.y)||std::abs(p.x)>1.00001||std::abs(p.y)>1.00001){
            err="Invalid normalized axis value.";return false;
        }
    }
    out.center=points[0];
    if(std::max(std::abs(out.center.x),std::abs(out.center.y))>0.35){err="Release the stick before capturing center.";return false;}
    for(int i=0;i<8;i++){
        out.measured[i]=points[i+1]-out.center;
        if(length(out.measured[i])<0.10){err="A notch is too close to center.";return false;}
    }
    out.sx=out.measured[2].x>0?1:-1;out.sy=out.measured[0].y>0?1:-1;
    for(int i=0;i<8;i++){
        Pt v=out.measured[i];
        double angle=std::atan2(v.y*out.sy,v.x*out.sx);
        double expected=pi/2-i*pi/4;
        if(std::abs(std::atan2(std::sin(angle-expected),std::cos(angle-expected)))>pi/6){
            err="A captured notch is out of order or the X/Y axes are swapped.";return false;
        }
        Pt b=out.measured[(i+1)%8];
        double d=cross(v,b),a=std::atan2(std::abs(d),dot(v,b));
        if(d*(-out.sx*out.sy)<=eps||a<=8*pi/180||a>=100*pi/180){
            err="Adjacent notch angles are invalid.";return false;
        }
        out.determinants[i]=d;
    }
    if(!(cardinal>=1&&cardinal<=127&&diagonal>cardinal*0.5&&diagonal<cardinal)){
        err="Diagonal must be greater than half the cardinal and less than cardinal.";return false;
    }
    out.target=target_vertices(cardinal,diagonal);
    out.valid=true;err.clear();return true;
}
inline Pt warp(Pt point,const Gate& g,double deadzone=0) {
    if(!g.valid||!std::isfinite(point.x)||!std::isfinite(point.y))return {};
    Pt p=point-g.center;
    deadzone=std::clamp(deadzone,0.,.20);
    if(length(p)<eps)return {};
    for(int i=0;i<8;i++){
        int j=(i+1)%8;
        double a=cross(p,g.measured[j])/g.determinants[i];
        double b=cross(g.measured[i],p)/g.determinants[i];
        if(a<-eps||b<-eps)continue;
        a=std::max(0.,a);b=std::max(0.,b);
        double t=a+b;
        if(t<=deadzone||t<eps)return {};
        double q=(std::min(1.,t)-deadzone)/(1-deadzone)/t;
        return (g.target[i]*a+g.target[j]*b)*q;
    }
    return {};
}
// Correction-off fallback: simple axis scaling to N64 units. Optional
// inversion is derived from completed calibration; no directional remap.
inline Pt baseline(Pt raw,double c,bool calibrated,const Gate& g){
    return {std::clamp(raw.x*(calibrated?g.sx:1.)*c,-127.,127.),
            std::clamp(raw.y*(calibrated?g.sy:-1.)*c,-127.,127.)};
}
inline int quantize(double v){return std::clamp(static_cast<int>(std::lround(v)),-127,127);}
}
