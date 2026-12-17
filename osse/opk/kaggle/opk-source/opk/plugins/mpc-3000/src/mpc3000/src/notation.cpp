#include "mpc3000/notation.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

namespace mpc3000 {
namespace {

constexpr std::array<const char*, 12> kPcNames = {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"};

std::string lower(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// Krumhansl-Kessler profiles, reduced. Inference only; not a guarantee.
constexpr std::array<double, 12> kMajorProfile = {6.35,2.23,3.48,2.33,4.38,4.09,2.52,5.19,2.39,3.66,2.29,2.88};
constexpr std::array<double, 12> kMinorProfile = {6.33,2.68,3.52,5.38,2.60,3.53,2.54,4.75,3.98,2.69,3.34,3.17};

double correlate(const std::array<double,12>& a, const std::array<double,12>& b) {
  double ma=0,mb=0; for(int i=0;i<12;++i){ma+=a[size_t(i)];mb+=b[size_t(i)];}
  ma/=12.0; mb/=12.0;
  double num=0,da=0,db=0;
  for(int i=0;i<12;++i){const double x=a[size_t(i)]-ma;const double y=b[size_t(i)]-mb;num+=x*y;da+=x*x;db+=y*y;}
  const double den=std::sqrt(da*db);
  return den>1e-9?num/den:0.0;
}

ChordAnalysis inferChord(const std::vector<const NoteEvent*>& notes, double startBeat, double lengthBeat) {
  ChordAnalysis c; c.startBeat=startBeat; c.lengthBeat=lengthBeat; c.noteCount=int(notes.size());
  if(notes.empty()){c.quality="unknown";c.symbol="";return c;}
  std::array<int,12> pcCounts{}; std::vector<int> pcs; int minPitch=127; int lowestPc=-1;
  for(const auto* n:notes){
    if(n->mute) continue;
    const int pc=normalizePc(n->pitch); pcCounts[size_t(pc)]++;
    if(std::find(pcs.begin(),pcs.end(),pc)==pcs.end()) pcs.push_back(pc);
    if(n->pitch<minPitch){minPitch=n->pitch;lowestPc=pc;}
  }
  std::sort(pcs.begin(),pcs.end()); c.pitchClasses=pcs; c.bassPc=lowestPc;
  if(pcs.empty()){c.quality="unknown";return c;}
  // Find root = pc that yields known triad pitch-class set; prefer lowest if tie.
  const std::string quals[]={"major","minor","diminished","augmented","sus2","sus4","dom7"};
  int bestRoot=pcs.front(); std::string bestQ="unknown"; int bestScore=-1;
  for(int root:pcs){
    const std::set<int> present(pcs.begin(),pcs.end());
    for(const auto& q:quals){
      const auto need=chordPitchClasses(root,q); int score=0;
      for(int p:need) if(present.count(p)) ++score;
      if(present.count(root)) ++score;
      if(score>bestScore){bestScore=score;bestRoot=root;bestQ=q;}
    }
  }
  if(bestScore<2){c.rootPc=lowestPc>=0?lowestPc:pcs.front();c.quality="unknown";c.symbol=pitchClassName(c.rootPc);return c;}
  c.rootPc=bestRoot;c.quality=bestQ;c.symbol=chordSymbol(bestRoot,bestQ);return c;
}

} // namespace

int normalizePc(int pc){int r=pc%12;if(r<0)r+=12;return r;}
std::string pitchClassName(int pc){return kPcNames[size_t(normalizePc(pc))];}

std::vector<int> scalePitchClasses(int rootPc,const std::string& mode){
  std::string m=lower(mode); rootPc=normalizePc(rootPc); std::vector<int> steps;
  if(m=="off"||m.empty()) return {0,1,2,3,4,5,6,7,8,9,10,11};
  if(m=="minor"||m=="aeolian") steps={0,2,3,5,7,8,10};
  else if(m=="dorian") steps={0,2,3,5,7,9,10};
  else if(m=="mixolydian") steps={0,2,4,5,7,9,10};
  else if(m=="lydian") steps={0,2,4,6,7,9,11};
  else if(m=="phrygian") steps={0,1,3,5,7,8,10};
  else if(m=="locrian") steps={0,1,3,5,6,8,10};
  else if(m=="harmonic_minor") steps={0,2,3,5,7,8,11};
  else steps={0,2,4,5,7,9,11}; // major/ionian + unknown
  std::vector<int> out; for(int s:steps) out.push_back(normalizePc(rootPc+s)); std::sort(out.begin(),out.end()); return out;
}

std::vector<int> chordPitchClasses(int rootPc,const std::string& quality){
  const std::string q=lower(quality); rootPc=normalizePc(rootPc); std::vector<int> rel;
  if(q=="minor"||q=="m") rel={0,3,7};
  else if(q=="diminished"||q=="dim") rel={0,3,6};
  else if(q=="augmented"||q=="aug") rel={0,4,8};
  else if(q=="sus2") rel={0,2,7};
  else if(q=="sus4") rel={0,5,7};
  else if(q=="dom7"||q=="7"||q=="dominant7") rel={0,4,7,10};
  else if(q=="maj7"||q=="major7") rel={0,4,7,11};
  else if(q=="min7"||q=="minor7"||q=="m7") rel={0,3,7,10};
  else rel={0,4,7}; // major
  std::vector<int> out; for(int r:rel) out.push_back(normalizePc(rootPc+r)); return out;
}

std::string chordSymbol(int rootPc,const std::string& quality){
  const std::string q=lower(quality); std::string suffix;
  if(q=="minor"||q=="m") suffix="m";
  else if(q=="diminished"||q=="dim") suffix="dim";
  else if(q=="augmented"||q=="aug") suffix="aug";
  else if(q=="sus2") suffix="sus2";
  else if(q=="sus4") suffix="sus4";
  else if(q=="dom7"||q=="7"||q=="dominant7") suffix="7";
  else if(q=="maj7"||q=="major7") suffix="maj7";
  else if(q=="min7"||q=="minor7"||q=="m7") suffix="m7";
  return pitchClassName(rootPc)+suffix;
}

std::string romanNumeral(int keyRootPc,const std::string& keyMode,int chordRootPc,const std::string& quality){
  keyRootPc=normalizePc(keyRootPc); chordRootPc=normalizePc(chordRootPc);
  const auto scale=scalePitchClasses(keyRootPc,keyMode=="off"?"major":keyMode);
  int degree=-1; for(size_t i=0;i<scale.size();++i) if(scale[i]==chordRootPc){degree=int(i);break;}
  if(degree<0) return "";
  static const char* kMajorRoman[]={"I","II","III","IV","V","VI","VII"};
  static const char* kMinorRoman[]={"i","ii","III","iv","v","VI","VII"};
  const bool minorKey=lower(keyMode)=="minor"||lower(keyMode)=="harmonic_minor";
  std::string base=(minorKey?kMinorRoman[degree%7]:kMajorRoman[degree%7]);
  const std::string q=lower(quality);
  if(q=="minor"||q=="m"||q=="min7"||q=="m7") for(char&c:base)c=char(std::tolower(static_cast<unsigned char>(c)));
  if(q=="dom7"||q=="7") base+="7";
  if(q=="diminished"||q=="dim") base+="dim";
  return base;
}

bool isPitchInScale(int pitch,int scaleRoot,const std::string& mode){
  const auto sc=scalePitchClasses(scaleRoot,mode=="off"?"major":mode);
  return std::find(sc.begin(),sc.end(),normalizePc(pitch))!=sc.end();
}

NotationReport analyzeNotation(const Pattern& pattern){
  NotationReport r; r.scaleRoot=normalizePc(pattern.scaleRoot); r.scaleMode=pattern.scaleMode;
  r.lengthBeats=pattern.lengthBeats; r.generatedLane=isGeneratedNotationLane(pattern);
  std::vector<const NoteEvent*> notes;
  int minPitch=127,maxPitch=0; double totalBeats=0.0;
  for(const auto& n:pattern.notes){
    if(n.mute) continue;
    notes.push_back(&n);
    minPitch=std::min(minPitch,n.pitch); maxPitch=std::max(maxPitch,n.pitch);
    totalBeats+=std::max(0.0,n.lengthBeat);
  }
  (void)totalBeats;
  r.noteCount=int(notes.size());
  if(notes.empty()){r.valid=false;r.key="unknown";r.detectedMode="unknown";return r;}
  r.valid=true; r.registerMin=minPitch; r.registerMax=maxPitch; r.registerCenter=(minPitch+maxPitch)/2;
  const double len=std::max(1e-9,pattern.lengthBeats); r.density=double(r.noteCount)/len;

  // Key inference when source doesn't pin scaleMode.
  std::array<double,12> pcHist{};
  for(const auto* n:notes){pcHist[size_t(normalizePc(n->pitch))]+=1.0+0.25*std::min(4.0,n->lengthBeat);}
  double best=-1e9; int bestRoot=r.scaleRoot; std::string bestMode="major";
  for(int root=0;root<12;++root){
    for(const char* mode:{"major","minor"}){
      (void)scalePitchClasses(root,mode);
      const auto& kp=mode[0]=='m'?kMinorProfile:kMajorProfile;
      std::array<double,12> rotated{};
      for(int i=0;i<12;++i){rotated[size_t(normalizePc(root+i))]=kp[size_t(i)];}
      const double score=correlate(pcHist,rotated);
      if(score>best){best=score;bestRoot=root;bestMode=mode;}
    }
  }
  if(pattern.scaleMode!="off"&&!pattern.scaleMode.empty()){r.scaleRoot=normalizePc(pattern.scaleRoot);r.scaleMode=pattern.scaleMode;r.detectedMode=pattern.scaleMode;}
  else {r.scaleRoot=bestRoot;r.scaleMode=bestMode;r.detectedMode=bestMode;}
  r.key=pitchClassName(r.scaleRoot)+(r.detectedMode=="minor"?"m":"");
  r.scalePitchClasses=scalePitchClasses(r.scaleRoot,r.scaleMode=="off"?r.detectedMode:r.scaleMode);

  // Simple per-beat chord inference on integer beats.
  const int beats=std::max(1,int(std::ceil(pattern.lengthBeats)));
  for(int b=0;b<beats;++b){
    std::vector<const NoteEvent*> onBeat;
    for(const auto* n:notes){
      const double s=n->startBeat; const double e=s+n->lengthBeat;
      if(s<=double(b)+1e-9&&e>=double(b+1)-1e-9) onBeat.push_back(n);
      else if(int(std::floor(s))==b) onBeat.push_back(n);
    }
    // de-dup pointers
    std::sort(onBeat.begin(),onBeat.end()); onBeat.erase(std::unique(onBeat.begin(),onBeat.end()),onBeat.end());
    if(onBeat.empty()) continue;
    ChordAnalysis c=inferChord(onBeat,double(b),1.0);
    if(c.rootPc>=0){c.roman=romanNumeral(r.scaleRoot,r.scaleMode=="off"?r.detectedMode:r.scaleMode,c.rootPc,c.quality);r.chords.push_back(c);}
  }
  for(const auto& c:r.chords){r.progression.push_back(c.symbol);r.romanProgression.push_back(c.roman);}
  return r;
}

NotationReport analyzeSequence(const SequencerState& sequence,const std::string& sourcePatternId){
  for(const auto& p:sequence.patterns){
    if(!sourcePatternId.empty()&&p.id==sourcePatternId) return analyzeNotation(p);
  }
  // Default: analyze first non-generated melodic/source pattern; never feed back generated output.
  for(const auto& p:sequence.patterns){if(!isGeneratedNotationLane(p)&&!p.notes.empty()) return analyzeNotation(p);}
  for(const auto& p:sequence.patterns){if(!isGeneratedNotationLane(p)) return analyzeNotation(p);}
  NotationReport r; r.valid=false; r.key="unknown"; r.detectedMode="unknown"; return r;
}

static std::string jsonEsc(const std::string& s) {
  std::string out; out.reserve(s.size() + 8);
  for (unsigned char c : s) {
    switch (c) {
      case '\\': out += "\\\\"; break;
      case '"': out += "\\\""; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) { char buf[7]; std::snprintf(buf, sizeof(buf), "\\u%04x", c); out += buf; }
        else out += char(c);
    }
  }
  return out;
}
static std::string jsonNum(double v) {
  char buf[64]; std::snprintf(buf, sizeof(buf), "%.17g", v); return buf;
}

std::string notationReportToJson(const NotationReport& r) {
  std::string j = "{";
  j += "\"valid\":"; j += r.valid ? "true" : "false";
  j += ",\"key\":\"" + jsonEsc(r.key) + "\"";
  j += ",\"scaleRoot\":" + std::to_string(r.scaleRoot);
  j += ",\"scaleMode\":\"" + jsonEsc(r.scaleMode) + "\"";
  j += ",\"detectedMode\":\"" + jsonEsc(r.detectedMode) + "\"";
  j += ",\"meterNumerator\":" + std::to_string(r.meterNumerator);
  j += ",\"meterDenominator\":" + std::to_string(r.meterDenominator);
  j += ",\"lengthBeats\":" + jsonNum(r.lengthBeats);
  j += ",\"noteCount\":" + std::to_string(r.noteCount);
  j += ",\"registerMin\":" + std::to_string(r.registerMin);
  j += ",\"registerMax\":" + std::to_string(r.registerMax);
  j += ",\"registerCenter\":" + std::to_string(r.registerCenter);
  j += ",\"density\":" + jsonNum(r.density);
  j += ",\"generatedLane\":"; j += r.generatedLane ? "true" : "false";
  j += ",\"scalePitchClasses\":[";
  for (size_t i=0;i<r.scalePitchClasses.size();++i){ if(i) j+=","; j+=std::to_string(r.scalePitchClasses[i]); }
  j += "],\"progression\":[";
  for (size_t i=0;i<r.progression.size();++i){ if(i) j+=","; j+="\""+jsonEsc(r.progression[i])+"\""; }
  j += "],\"romanProgression\":[";
  for (size_t i=0;i<r.romanProgression.size();++i){ if(i) j+=","; j+="\""+jsonEsc(r.romanProgression[i])+"\""; }
  j += "],\"chords\":[";
  for (size_t i=0;i<r.chords.size();++i){ const auto& c=r.chords[i]; if(i) j+=",";
    j += "{\"rootPc\":"+std::to_string(c.rootPc)+",\"bassPc\":"+std::to_string(c.bassPc);
    j += ",\"quality\":\""+jsonEsc(c.quality)+"\",\"symbol\":\""+jsonEsc(c.symbol)+"\",\"roman\":\""+jsonEsc(c.roman)+"\"";
    j += ",\"startBeat\":"+jsonNum(c.startBeat)+",\"lengthBeat\":"+jsonNum(c.lengthBeat)+",\"noteCount\":"+std::to_string(c.noteCount);
    j += ",\"pitchClasses\":["; for(size_t k=0;k<c.pitchClasses.size();++k){ if(k) j+=","; j+=std::to_string(c.pitchClasses[k]); } j+="]}";
  }
  j += "]}";
  return j;
}

} // namespace mpc3000
