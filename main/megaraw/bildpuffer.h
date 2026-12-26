#pragma once
#include "hook_copy.h"
#include <algorithm>
#include <utility>

// Sieben Bit im Mapper, der aktuelle Abschnitt wird noch beschrieben.
struct Bildpuffer {
    hookcopy::Programm p;
    int zuletzt=-1, sperre=-1, fehler=0;
    uint64_t zeit=0;
    // Bis zu so vielen fehlenden Bildern (rund 0,25 s) bleiben die
    // Trefferzaehler stehen.
    static constexpr int kKurzeLuecke=12;
    int luecke=0;           // fehlende Bilder seit dem letzten gueltigen
    uint64_t pauseMax=0;    // laengster Abstand zweier Abfragen in ms
    unsigned gut=0, verworfen=0;
    unsigned alt=0,kurz=0,falsch=0,stapel=0,gesperrt=0;

    int stand=0;

    static int diff(int a,int b){return (a+128-b)%128;}
    bool gueltig(const std::vector<uint8_t>& b,int nr,int stand) const {
        if (diff(stand,nr)>=p.tiefe || stand==nr || b.size()<p.groesse ||
            (b[p.pruefPos]*256+b[p.pruefPos+1])!=hookcopy::kPruefwert) return false;
        if(p.spPos){
            const auto s=p.spPos;
            if(b[s+1]==0xff){
                uint32_t oben=b[s+2]*256+b[s+3];
                // Unterhalb von FF0000 liegt kein Offset dieses 64-KB-Fensters.
                auto it=p.lage.lower_bound(oben>uint32_t(p.stapel)?oben-p.stapel:0);
                if(it!=p.lage.end() && it->first<oben) return false;
            }
        }
        return true;
    }

    template<class Mapper,class Auswerten>
    void lesen(Mapper& m,uint64_t jetzt,Auswerten auswerten){
        stand=m.ringStatus()&127;
        const int neu=(stand+127)&127;
        if(zuletzt>=0) pauseMax=std::max(pauseMax,jetzt-zeit);
        if(zuletzt<0 || jetzt-zeit>1500){
            if(zuletzt>=0) luecke+=128;   // Zaehler womoeglich uebergelaufen
            zuletzt=(neu+127)&127;
        }
        zeit=jetzt;
        int n=diff(neu,zuletzt);
        if(!n)return;
        if(n>=p.tiefe){
            alt+=n-p.tiefe+1;
            verworfen+=n-p.tiefe+1;
            luecke+=n-p.tiefe+1;
            n=p.tiefe-1;
        }
        std::vector<std::vector<uint8_t>> bilder;
        for(int i=n-1;i>=0;--i)
            bilder.push_back(m.readRing(diff(neu,i),p.abschnitt,p.groesse));
        stand=m.ringStatus()&127;
        if(p.post || p.hint){
            const int f=m.readReg(0xB004,1).at(0);
            if(f!=fehler){fehler=f; sperre=(stand+3)&127;}
        }
        for(const auto& b:bilder){
            zuletzt=diff(neu,--n);
            if(sperre>=0 && diff(sperre,zuletzt)>=64) sperre=-1;
            if(sperre>=0 || !gueltig(b,zuletzt,stand)){
                if(sperre>=0)++gesperrt;
                else if(diff(stand,zuletzt)>=p.tiefe || stand==zuletzt)++alt;
                else if(b.size()<p.groesse)++kurz;
                else if((b[p.pruefPos]*256+b[p.pruefPos+1])!=hookcopy::kPruefwert)++falsch;
                else ++stapel;
                ++verworfen;
                ++luecke;
                continue;
            }
            auswerten(b,luecke);
            luecke=0;
            ++gut;
        }
    }
};
