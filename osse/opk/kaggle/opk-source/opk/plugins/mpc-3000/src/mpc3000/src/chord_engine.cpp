#include "mpc3000/chord_engine.h"

#include <algorithm>
#include <cmath>
#include <random>

namespace mpc3000 {
namespace {

std::string lower(std::string s){for(char&c:s)c=char(std::tolower(static_cast<unsigned char>(c)));return s;}

Chord chordFromRoman(int keyRootPc,const std::string& mode,const std::string& roman){
  const bool minor=lower(mode)=="minor"||lower(mode)=="harmonic_minor";
  // map roman to degree + quality
  std::string r=lower(roman); const auto sc=scalePitchClasses(keyRootPc,mode=="off"?"major":mode);
  int degree=0; bool seventh=false;
  if(r=="i"||r=="1")degree=0; else if(r=="ii"||r=="2")degree=1; else if(r=="iii"||r=="3")degree=2;
  else if(r=="iv"||r=="4")degree=3; else if(r=="v"||r=="5")degree=4; else if(r=="vi"||r=="6")degree=5;
  else if(r=="vii"||r=="7")degree=6;
  if(r.find("vii")==0)degree=6;
  if(!r.empty()&&r.back()=='7'){seventh=true;}
  int root=sc[size_t(degree%sc.size())];
  // quality from case in original roman if available
  std::string q;
  const std::string orig=roman;
  bool isMinor=false; if(!orig.empty()){char c=orig[0];isMinor=(c>='a'&&c<='z');}
  if(orig.size()>=1&&(orig.find("dim")!=std::string::npos||orig.find("°")!=std::string::npos)) q="diminished";
  else if(seventh&&(orig.find("V")!=std::string::npos||orig.find("v")!=std::string::npos)&&degree==4) q=isMinor?"min7":"dom7";
  else if(seventh) q=isMinor?"min7":"maj7";
  else q=isMinor?"minor":"major";
  if(minor&&degree==4&&!seventh) q="minor"; // natural minor v; can be raised in harmonic minor later
  return makeChord(root,q,keyRootPc,mode);
}

std::vector<std::string> styleProgression(const std::string& style,bool minor){
  const std::string s=lower(style);
  if(minor){
    if(s.find("blues")!=std::string::npos) return {"i","iv","v","i","VII","III","VII","i"};
    if(s.find("jazz")!=std::string::npos||s.find("bebop")!=std::string::npos) return {"i","iv","VII","III","VI","ii","V","i"};
    if(s.find("dark")!=std::string::npos||s.find("gothic")!=std::string::npos) return {"i","VI","III","VII","i","VI","VII","i"};
    return {"i","VII","VI","VII","i","iv","VII","i"};
  }
  if(s.find("blues")!=std::string::npos) return {"I","IV","I","I","IV","IV","I","I","V","IV","I","V"};
  if(s.find("jazz")!=std::string::npos||s.find("bebop")!=std::string::npos||s.find("bossa")!=std::string::npos) return {"I","vi","ii","V","I","vi","ii","V","iii","VI","ii","V"};
  if(s.find("funk")!=std::string::npos||s.find("groove")!=std::string::npos) return {"i","iv","i","VII","i","iv","VII","i"};
  if(s.find("modal")!=std::string::npos) return {"I","IV","I","IV","I","VII","IV","I"};
  if(s.find("classic")!=std::string::npos||s.find("functional")!=std::string::npos) return {"I","V","vi","IV","I","V","IV","V"};
  return {"I","vi","IV","V","I","vi","IV","V"};
}

} // namespace

Chord makeChord(int rootPc,const std::string& quality,int keyRootPc,const std::string& keyMode){
  Chord c; c.rootPc=normalizePc(rootPc); c.quality=lower(quality); if(c.quality.empty())c.quality="major";
  c.pitchClasses=chordPitchClasses(c.rootPc,c.quality); c.symbol=chordSymbol(c.rootPc,c.quality);
  c.roman=romanNumeral(keyRootPc,keyMode,c.rootPc,c.quality); return c;
}

Progression generateProgressionForKey(int keyRootPc,const std::string& mode,const ProgressionOptions& options){
  NotationReport src; src.valid=true; src.scaleRoot=normalizePc(keyRootPc); src.scaleMode=mode; src.detectedMode=mode; src.key=pitchClassName(src.scaleRoot); src.lengthBeats=options.lengthBeats;
  ProgressionOptions o=options; o.keyRootPc=normalizePc(keyRootPc); o.mode=mode; return generateProgression(src,o);
}

Progression generateProgression(const NotationReport& source,const ProgressionOptions& options){
  Progression p; p.keyRootPc=options.keyRootPc>=0?normalizePc(options.keyRootPc):(source.scaleRoot>=0?source.scaleRoot:0);
  p.mode=options.mode.empty()?(source.scaleMode!="off"&&!source.scaleMode.empty()?source.scaleMode:source.detectedMode):options.mode; if(p.mode=="off"||p.mode.empty())p.mode="major";
  p.key=pitchClassName(p.keyRootPc)+(p.mode=="minor"?"m":""); p.lengthBeats=double(std::max(1,options.lengthBeats)); p.styleArchetype=options.styleArchetype;
  p.meterNumerator=source.meterNumerator>0?source.meterNumerator:4; p.meterDenominator=source.meterDenominator>0?source.meterDenominator:4;
  const int chordLen=std::max(1,options.chordLengthBeats); const int count=std::max(1,int(std::ceil(p.lengthBeats/chordLen)));
  const bool minor=lower(p.mode)=="minor"||lower(p.mode)=="harmonic_minor";
  std::vector<std::string> roman=styleProgression(options.styleArchetype,minor);
  // Respect observed progression when source has chords and no explicit style override.
  if(options.styleArchetype=="classic-functional"&&source.romanProgression.size()>=2){roman=source.romanProgression;}
  for(int i=0;i<count;++i){
    const std::string r=roman[size_t(i%roman.size())]; Chord c=chordFromRoman(p.keyRootPc,p.mode,r);
    if(options.secondaryDominants&&i%4==2){c=makeChord((c.rootPc+7)%12,"dom7",p.keyRootPc,p.mode);}
    ProgressionEvent ev; ev.chord=c; ev.startBeat=double(i*chordLen); ev.lengthBeat=double(chordLen); ev.bassPc=c.rootPc; ev.inversion=i%4==3?1:0;
    if(options.cadence&&i==count-1){ev.chord=makeChord(p.keyRootPc,minor?"minor":"major",p.keyRootPc,p.mode);ev.chord.roman=minor?"i":"I";ev.inversion=0;ev.bassPc=ev.chord.rootPc;}
    if(options.cadence&&count>=2&&i==count-2){ev.chord=makeChord((p.keyRootPc+7)%12,minor?"min7":"dom7",p.keyRootPc,p.mode);ev.chord.roman=minor?"v":"V";ev.bassPc=ev.chord.rootPc;ev.inversion=0;}
    p.events.push_back(ev);
  }
  return p;
}

int nearestChordTone(int pitch,const std::vector<int>& chordPcs,int registerMin,int registerMax){
  if(chordPcs.empty())return std::clamp(pitch,registerMin,registerMax);
  int best=pitch; int bestDist=1<<28;
  for(int cand=registerMin;cand<=registerMax;++cand){
    if(std::find(chordPcs.begin(),chordPcs.end(),normalizePc(cand))==chordPcs.end()) continue;
    const int d=std::abs(cand-pitch); if(d<bestDist){bestDist=d;best=cand;}
  }
  return best;
}

std::vector<NoteEvent> realizeProgression(const Progression& progression,const VoicingOptions& options){
  std::vector<NoteEvent> out; if(progression.events.empty())return out;
  const std::string role=lower(options.role); const int rmin=std::min(options.registerMin,options.registerMax); const int rmax=std::max(options.registerMin,options.registerMax);
  std::mt19937 rng(unsigned(options.seed)); int prevPitch=(rmin+rmax)/2; int counter=0;
  auto push=[&](double start,double len,int pitch,int vel,const std::string& id){
    pitch=std::clamp(pitch,rmin,rmax); if(options.chordTonesOnly){/* chord/scale filtering applied at choice time */}
    NoteEvent n; n.id=id; n.pitch=pitch; n.startBeat=std::max(0.0,start); n.lengthBeat=std::max(0.05,len); n.velocity=std::clamp(vel,1,127); n.cc74=0; n.mute=false; out.push_back(std::move(n));
  };
  for(const auto& ev:progression.events){
    const auto& pcs=ev.chord.pitchClasses; const int root=ev.chord.rootPc;
    if(role=="bass"){
      const int bassPc=ev.bassPc>=0?ev.bassPc:root; int pitch=nearestChordTone(std::max(rmin,36),{bassPc},rmin,rmax);
      push(ev.startBeat,std::min(ev.lengthBeat,2.0),pitch,options.velocity,"chord-bass-"+std::to_string(counter++));
      continue;
    }
    if(role=="comping"||role=="accompaniment"||role=="chord"){
      // comp chord on beat + offbeat, voice-lead smoothly
      int inv=ev.inversion%std::max<size_t>(1,pcs.size()); std::vector<int> ordered=pcs; std::rotate(ordered.begin(),ordered.begin()+inv,ordered.end());
      int base=nearestChordTone(prevPitch,ordered,rmin,rmax);
      std::vector<int> voicing; int p=base; for(size_t i=0;i<ordered.size();++i){voicing.push_back(p);p=nearestChordTone(p+1,ordered,rmin,rmax);}
      std::sort(voicing.begin(),voicing.end()); voicing.erase(std::unique(voicing.begin(),voicing.end()),voicing.end());
      for(double off:{0.0,2.0}) if(off<ev.lengthBeat){for(int v:voicing){push(ev.startBeat+off,std::min(1.5,ev.lengthBeat-off),v,options.velocity-6,"chord-"+std::to_string(counter++));}}
      prevPitch=voicing.empty()?base:voicing.front(); continue;
    }
    // melody/accompaniment: walk chord tones on a grid, smooth voice leading, seeded variation
    const double grid=std::max(0.125,options.noteLengthBeats); const int steps=std::max(1,int(std::round(ev.lengthBeat/grid)));
    for(int s=0;s<steps;++s){
      const auto pc=pcs[size_t((s+counter)%pcs.size())]; int pitch=nearestChordTone(prevPitch,{pc},rmin,rmax);
      if(options.smoothVoiceLeading){// prefer small motion
        int best=pitch;int bestD=1<<28;for(int cand=rmin;cand<=rmax;++cand){if(normalizePc(cand)!=pc)continue;int d=std::abs(cand-prevPitch);if(d<bestD){bestD=d;best=cand;}}pitch=best;}
      if((s+counter)%5==4&&steps>3){/* rest cell for breathing */++counter;continue;}
      double start=ev.startBeat+s*grid; double humanize=0.0; int vel=options.velocity;
      if(options.humanizeBeats>0.0){std::uniform_real_distribution<double>d(-options.humanizeBeats,options.humanizeBeats);humanize=d(rng);}
      if(options.humanizeVelocity>0.0){std::uniform_int_distribution<int>d(-int(20*options.humanizeVelocity),int(20*options.humanizeVelocity));vel+=d(rng);}
      push(start+humanize,grid*0.95,pitch,vel,"mel-"+std::to_string(counter++)); prevPitch=pitch;
    }
  }
  std::sort(out.begin(),out.end(),[](const NoteEvent&a,const NoteEvent&b){return a.startBeat<b.startBeat;}); return out;
}

double scoreVoiceLeading(const std::vector<NoteEvent>& notes){
  if(notes.size()<2)return 0.0; double score=0.0; int prev=notes.front().pitch;
  for(size_t i=1;i<notes.size();++i){const int cur=notes[i].pitch;const int d=std::abs(cur-prev);score+=d*d;if(d>12)score+=50.0;prev=cur;}
  return score/double(notes.size()-1);
}

} // namespace mpc3000
