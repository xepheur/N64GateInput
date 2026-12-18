// SPDX-License-Identifier: GPL-2.0-or-later
#include "../src/gate.hpp"
#include "../src/profile.hpp"
#include <cassert>
#include <iostream>
#include <sstream>

bool near(gate::Pt a,gate::Pt b){return gate::length(a-b)<1e-7;}
bool same_profile(const profile::Config& a,const profile::Config& b){
    if(a.device!=b.device||a.x!=b.x||a.y!=b.y||a.cardinal!=b.cardinal||a.diagonal!=b.diagonal||
       a.deadzone!=b.deadzone||a.enabled!=b.enabled||a.calibrated!=b.calibrated||a.style!=b.style)return false;
    for(size_t i=0;i<a.points.size();i++)if(!near(a.points[i],b.points[i]))return false;
    for(size_t i=0;i<a.bindings.size();i++){
        auto x=a.bindings[i],y=b.bindings[i];
        if(x.type!=y.type||x.index!=y.index||x.dir!=y.dir)return false;
    }
    return true;
}
int main(){
    using namespace gate;
    Points p={Pt{.01,-.02},Pt{.025,-.75},Pt{.52,-.52},Pt{.78,-.01},
        Pt{.54,.51},Pt{.015,.73},Pt{-.54,.50},Pt{-.72,-.02},Pt{-.39,-.63}};
    const auto oem=preset(Style::Oem),hori=preset(Style::Hori),legacy=preset(Style::Custom);
    assert(oem.cardinal==85&&oem.diagonal==70);
    assert(hori.cardinal==100&&hori.diagonal==75);
    assert(legacy.cardinal==85&&legacy.diagonal==60);
    const std::array<Pt,8> oem_reference={Pt{0,85},Pt{70,70},Pt{85,0},Pt{70,-70},Pt{0,-85},Pt{-70,-70},Pt{-85,0},Pt{-70,70}};
    const std::array<Pt,8> hori_reference={Pt{0,100},Pt{75,75},Pt{100,0},Pt{75,-75},Pt{0,-100},Pt{-75,-75},Pt{-100,0},Pt{-75,75}};
    int assertions=0;
    for(auto target:{oem,hori,legacy})for(int sx:{-1,1})for(int sy:{-1,1}){
        Points points=p;for(auto& v:points){v.x*=sx;v.y*=sy;}
        Gate g;std::string err;assert(build(points,target.cardinal,target.diagonal,g,err));
        assert(near(warp(points[0],g),{}));
        for(int i=0;i<8;i++){
            int j=(i+1)%8;const auto got=warp(points[i+1],g);
            assert(near(got,g.target[i]));
            if(target.diagonal==70)assert(near(got,oem_reference[i]));
            if(target.diagonal==75)assert(near(got,hori_reference[i]));
            // Confirm the integer returned to Mupen64Plus, not just float.
            assert(quantize(got.x)==int(g.target[i].x));
            assert(quantize(got.y)==int(g.target[i].y));
            for(double a:{0.,.1,.4,.7,1.,1.4})for(double b:{0.,.1,.4,.7,1.,1.4}){
                Pt input=g.center+g.measured[i]*a+g.measured[j]*b;
                Pt expected=(g.target[i]*a+g.target[j]*b)*(1/std::max(1.,a+b));
                assert(near(warp(input,g),expected));assertions++;
            }
        }
        assert(near(warp(g.center+g.measured[0]*.01,g,.02),{}));
        assert(near(warp(g.center+g.measured[0]*.51,g,.02),g.target[0]*.5));
    }
    Gate g;std::string err;
    auto invalid=p;invalid[2]=invalid[1];assert(!build(invalid,85,60,g,err));
    assert(!build(p,85,30,g,err));assert(!build(p,85,85,g,err));
    assert(quantize(60.1)==60);assert(quantize(-60.7)==-61);

    // Simulate the actual v0.1.0 config body without the new optional suffix.
    profile::Config before;
    before.device="0123456789abcdef0123456789abcdef:2";
    before.x=4;before.y=5;before.cardinal=85;before.diagonal=60;before.deadzone=3;
    before.style=Style::Custom;before.calibrated=true;before.points=p;
    before.bindings[0]={profile::Button,3,0};before.bindings[4]={profile::Axis,2,-1};
    before.bindings[10]={profile::Hat,0,1};
    std::ostringstream old_file;
    profile::write(old_file,before);
    std::string old_body=old_file.str().substr(0,old_file.str().find("gate_style "));
    std::istringstream old_stream(old_body);profile::Config migrated;
    assert(profile::read(old_stream,migrated));assert(same_profile(before,migrated));
    // Exact preset switch changes only the target/style. Device, axes,
    // captured measurements, deadzone and buttons survive the round trip.
    for(auto style:{Style::Oem,Style::Hori,Style::Custom}){
        auto updated=migrated;auto target=preset(style);
        updated.style=style;updated.cardinal=target.cardinal;updated.diagonal=target.diagonal;
        std::ostringstream serialized;profile::write(serialized,updated);
        std::istringstream input(serialized.str());profile::Config restored;
        assert(profile::read(input,restored));assert(same_profile(restored,updated));
        // Return to original values to compare all preserved fields.
        restored.cardinal=migrated.cardinal;restored.diagonal=migrated.diagonal;restored.style=migrated.style;
        assert(same_profile(restored,migrated));
    }
    // Even custom targets that equal a preset retain an explicit Custom style.
    auto custom=migrated;custom.cardinal=85;custom.diagonal=70;
    std::ostringstream custom_out;profile::write(custom_out,custom);
    std::istringstream custom_in(custom_out.str());profile::Config restored;
    assert(profile::read(custom_in,restored));assert(restored.style==Style::Custom);
    std::cout<<"PASS: "<<assertions<<" sector/polarity cases, exact OEM and Hori integer vertices, custom mode, deadzone, invalid gates, and legacy profile migration/round trips.\n";
}
