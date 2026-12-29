#pragma once
#include "hook_copy.h"
#include "bildtakt.h"
#include "ringlesen.h"
#include <algorithm>
#include <utility>

// Sieben Bit im Mapper, der aktuelle Abschnitt wird noch beschrieben.
struct Bildpuffer {
    hookcopy::Programm p;
    int zuletzt=-1, sperre=-1, fehler=0;
    uint64_t zeit=0;
    int luecke=0;           // fehlende Bilder seit dem letzten gueltigen
    uint64_t pauseMax=0;    // laengster Abstand zweier Abfragen in ms
    unsigned gut=0, verworfen=0;
    unsigned alt=0,summe=0,stapel=0,gesperrt=0,unklar=0;

    // Die ersten verworfenen Abschnitte, fuer das Protokoll.
    static constexpr size_t kMuster=24;
    unsigned ohneMarke=0,falscheSumme=0,uneinig=0;
    std::vector<ringlesen::Befund> muster;

    int stand=0;
    Bildtakt takt;
    int gezaehlt=-1;        // Zaehlerstand bei der letzten Zeitmessung
    int still=0;            // Bilder ohne VBlank-Interrupt seit dem letzten gueltigen
    int vorsicht=0;
    unsigned ueberlast=0;
    // Laenger steht kein Spiel nur wegen Ueberlast: wie fehlende Bilder.
    static constexpr int kStillMax=120;

    static int diff(int a,int b){return (a+128-b)%128;}
    bool gueltig(const std::vector<uint8_t>& b,int nr,int stand) const {
        if (diff(stand,nr)>=p.tiefe || stand==nr || !hookcopy::abschnittStimmt(p,b)) return false;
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

    // uhr() in ms. angehalten: die Konsole zeigt gerade ein Popup, das Spiel steht.
    template<class Mapper,class Uhr,class Auswerten>
    void lesen(Mapper& m,Uhr uhr,bool angehalten,Auswerten auswerten){
        const double vor=uhr();
        const uint64_t jetzt=uint64_t(vor);
        // Zaehlerstaende gelten erst nach drei zueinander passenden Lesungen:
        // Ein falscher Stand wuerde alte Bilder als neue ausgeben.
        using ringlesen::Grenze;
        auto ringStand=[&](Grenze g){return ringlesen::zaehler([&]{return int(m.ringStatus()&127);},128,1,g);};
        const int anfang=ringStand(Grenze::Unten);
        if(anfang<0){++unklar;return;}
        const double nach=uhr();
        // Mehr Bilder, als seit der letzten Abfrage Zeit war, oder rueckwaerts:
        // falsche Lesung. Der naechste Aufruf liest neu.
        if(gezaehlt>=0 && zuletzt>=0 && jetzt-zeit<=1500 && diff(anfang,gezaehlt)>int((nach-double(zeit))/16)+3){++unklar;return;}
        stand=anfang;
        const int neu=(stand+127)&127;
        if(zuletzt>=0) pauseMax=std::max(pauseMax,jetzt-zeit);
        if(zuletzt<0 || jetzt-zeit>1500){
            // Zaehler womoeglich uebergelaufen: Zahl der Bilder nach oben abschaetzen.
            if(zuletzt>=0) luecke+=128+int(std::min<uint64_t>(jetzt-zeit,uint64_t(1)<<28)/16);
            zuletzt=(neu+127)&127;
            takt.neu();
            gezaehlt=-1;
        }
        if(angehalten) takt.neu();
        const int zuwachs=gezaehlt<0?0:diff(anfang,gezaehlt);
        if(zuwachs<64){
            const int n=takt.fehlend(vor,nach,zuwachs);
            still+=n;
            ueberlast+=n;
            gezaehlt=anfang;
        }
        int n=diff(neu,zuletzt);
        if(!n){zeit=jetzt;return;}
        if(n>=p.tiefe){
            alt+=n-p.tiefe+1;
            verworfen+=n-p.tiefe+1;
            luecke+=n-p.tiefe+1;
            n=p.tiefe-1;
            zuletzt=diff(neu,n);
        }
        std::vector<std::vector<uint8_t>> bilder;
        for(int i=n-1;i>=0;--i){
            ringlesen::Befund bf;
            bilder.push_back(ringlesen::abschnitt([&]{return m.readRing(diff(neu,i),p.abschnitt,p.groesse);},p,vorsicht,&bf));
            if(bilder.back().empty()){
                if(bf.ohneMarke==ringlesen::kVersuche)++ohneMarke;
                else if(bf.falscheSumme==ringlesen::kVersuche)++falscheSumme;
                else ++uneinig;
                if(muster.size()<kMuster)muster.push_back(bf);
            }
        }
        const int ende=ringStand(Grenze::Oben);
        int f=fehler;
        if(p.post || p.hint) f=ringlesen::zaehler([&]{return int(m.readReg(0xB004,1).at(0));},256,0,Grenze::Oben);
        // Ohne sicheren Stand wird nichts ausgewertet, der naechste Aufruf
        // liest dieselben Bilder noch einmal.
        if(ende<0 || f<0){++unklar;return;}
        stand=ende;
        zeit=jetzt;
        if(f!=fehler){fehler=f; sperre=(stand+3)&127;}
        for(const auto& b:bilder){
            zuletzt=diff(neu,--n);
            if(sperre>=0 && diff(sperre,zuletzt)>=64) sperre=-1;
            if(sperre>=0 || !gueltig(b,zuletzt,stand)){
                if(sperre>=0)++gesperrt;
                else if(diff(stand,zuletzt)>=p.tiefe || stand==zuletzt)++alt;
                else if(b.empty())++summe;
                else ++stapel;
                ++verworfen;
                ++luecke;
                continue;
            }
            if(luecke || still>kStillMax){ luecke+=still; still=0; }
            auswerten(b,luecke,still);
            luecke=still=0;
            ++gut;
        }
    }
};
