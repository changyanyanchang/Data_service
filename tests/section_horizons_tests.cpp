// Synthetic fixtures only. Reuse the bounded SEG-Y generator, not its test main.
#define main seismicAdapterContractMain
#include "seismic_service_tests.cpp"
#undef main
#include <QCryptographicHash>

int main(int argc,char** argv){
  QCoreApplication app(argc,argv);
  try{
    QTemporaryDir temp;check(temp.isValid(),"temporary overlay fixture");
    DataService ds;std::string error;const auto root=utf8(temp.path()+"/overlay");
    check(ds.createProject(root,"Overlay",error),error);
    const auto file=temp.filePath("volume.sgy");fixture(file);const auto volumeId=importVolume(ds,file,error);
    const auto source=temp.filePath("horizons.txt");QFile raw(source);check(raw.open(QIODevice::WriteOnly),"horizon source");raw.write("synthetic horizons");raw.close();
    ParsedFile parsed;parsed.kind="test";parsed.status="parsed";
    for(int h=0;h<4;++h){
      SeismicHorizon surface;surface.horizonName=h==0?"T70":h==1?"T72":h==2?"NEG":"SPARSE";
      surface.timeUnit=h==0?"s":"ms";surface.timeType=h==0?"OWT":"TWT";
      for(int i:{100,h==3?140:104})for(int x:{200,h==3?240:204}){
        const double top=100+(i-100)*2.5+(x-200)*5.;
        const double time=h==0?top/2000.:h==1?top+40:h==2?-9.:top;
        surface.points.push_back({i,x,500000.+x,4000000.+i,time});
      }
      if(h==0)surface.points.push_back({104,202,500202,4000104,Missing});
      // A picked row elsewhere on the surface must not hide the local cell.
      if(h==1){
        surface.points.push_back({102,500,500500,4000102,999});
        // A nearer row with an overwide crossline gap cannot mask the bounded cell.
        for(int x:{160,244})surface.points.push_back({102,x,500000.+x,4000102.,145.+(x-200)*5.});
        // Local adjacent rows can have different crossline sampling. Both still
        // bracket the requested crossline, with a plane providing an exact oracle.
        for(int x:{201,205})surface.points.push_back({103,x,500000.+x,4000103.,147.5+(x-200)*5.});
      }
      parsed.horizons.push_back(surface);
    }
    long long sourceId=0;
    const auto hash=QCryptographicHash::hash("synthetic horizons",QCryptographicHash::Sha256).toHex().toStdString();
    check(ds.importPreparedFile(utf8(source),utf8(source),utf8(source),hash,parsed,sourceId,error),error);
    std::vector<DataEntry> horizons;check(ds.listData("horizons",0,horizons,error)&&horizons.size()==4,error);
    StratigraphicScheme scheme;scheme.id="default";scheme.name="Synthetic scheme";
    for(int i=0;i<2;++i){StratigraphicBoundary b;b.name=i?"T72":"T70";b.order=i;b.seismicHorizonResourceId=horizons[i].id;scheme.boundaries.push_back(b);}
    framework::deriveUnits(scheme);StratigraphicScheme committed;std::vector<FrameworkIssue> issues;
    check(ds.commitStratigraphicScheme(scheme,{},committed,issues,error),error);
    SectionHorizonQuery query;query.volumeId=volumeId;query.undeclaredTimeUnit="ms";query.undeclaredTimeType="TWT";
    query.columns={{100,200,true},{100,202,true},{104,202,true},{100,200,false},{110,210,true},{100,200,true}};
    SectionHorizonResult result;check(ds.readSectionHorizons(query,result,error),error);
    const auto named=[&](const std::string& name)->const SectionHorizonCurve&{
      const auto it=std::find_if(result.curves.begin(),result.curves.end(),[&](const auto& c){return c.name==name;});
      check(it!=result.curves.end(),"expected curve "+name);return *it;
    };
    check(result.curves.size()==4,"only sampled horizons are returned");
    check(result.bands.size()==1&&result.bands[0].subdivision==0,"one full interpreted interval");
    check(result.bands[0].topCurveId==named("T70").id&&result.bands[0].bottomCurveId==named("T72").id,
          "band endpoints use the linked surfaces");
    check(named("T70").timesMs[0]==100&&std::abs(named("T70").timesMs[1]-110)<1e-9,"exact OWT seconds and bounded interpolation become TWT ms");
    check(std::isnan(named("T70").timesMs[2])&&std::isnan(named("T70").timesMs[3])&&std::isnan(named("T70").timesMs[4]),"explicit null, missing trace and outside remain gaps");
    check(named("T70").timesMs[5]==100&&named("NEG").timesMs[0]==-9,"duplicate column order and signed source time preserved");
    const auto originalColumns=query.columns;query.columns={{102,202,true}};
    check(ds.readSectionHorizons(query,result,error),error);
    check(std::abs(named("T72").timesMs[0]-155)<1e-9,"choose enclosing rows at the requested crossline, not a distant partial row");
    const auto blocked=std::find_if(result.curves.begin(),result.curves.end(),[](const auto &c){return c.name=="T70";});
    check(blocked==result.curves.end()||std::isnan(blocked->timesMs[0]),"a local explicit-null corner still blocks interpolation");
    query.columns=originalColumns;check(ds.readSectionHorizons(query,result,error),error);
    const auto oldRevision=committed.revision.value;
    committed.intervals[0].status="invalid";
    check(ds.commitStratigraphicScheme(committed,oldRevision,scheme,issues,error),error);
    check(ds.readSectionHorizons(query,result,error)&&result.bands.empty(),"invalid intervals have no band");
    query.revision=oldRevision;check(ds.readSectionHorizons(query,result,error),error);
    check(result.revision==oldRevision&&result.bands.size()==1,"explicit historical revision and band topology retained");
    check(!ds.readSectionHorizons(query,result,error,[]{return true;})&&result.curves.empty(),"cancel has no stale output");
    check(ds.readSectionHorizons(query,result,error),"read snapshot released after cancellation");
    ds.closeProject();check(QFile::remove(file),"external volume removed to prove metadata-only query");
    check(ds.openProjectReadOnly(root,error),error);check(ds.readSectionHorizons(query,result,error)&&result.curves.size()==4,"readonly reopen works without SEG-Y amplitudes");
    query.columns={{120,220,true}};query.revision.clear();check(ds.readSectionHorizons(query,result,error),error);
    check(named("SPARSE").timesMs[0]==250&&result.bands.empty(),"40-line sparse grid interpolates; unrelated surfaces do not invent intervals");
    query.interpolationRadius=30;check(ds.readSectionHorizons(query,result,error)&&result.curves.empty(),"oversize cells do not create isolated interpolated islands at their centre");
    query.interpolationRadius=2;check(ds.readSectionHorizons(query,result,error)&&result.curves.empty(),"explicit small neighbourhood remains bounded");
    query.columns.clear();check(!ds.readSectionHorizons(query,result,error)&&result.curves.empty(),"invalid query clears old data");
    // 二级层位（horizon_charisma）验证：默认排除、显式开启返回且不污染一级层段带。
    ds.closeProject();
    check(ds.openProject(root,error),error);
    {
      ParsedFile secParsed;secParsed.kind="test";secParsed.status="parsed";
      SeismicHorizon sec;sec.horizonName="(70-72)1_charisma";sec.timeUnit="ms";sec.timeType="TWT";
      sec.level=2;sec.parentTop="70";sec.parentBottom="72";sec.sourceIndex=1;
      for(int i:{100,104})for(int x:{200,204})sec.points.push_back({i,x,500000.+x,4000000.+i,120.+(i-100)*2.5+(x-200)*5.});
      secParsed.horizons.push_back(sec);
      const auto secSrc=temp.filePath("(70-72)1_charisma");QFile sf(secSrc);check(sf.open(QIODevice::WriteOnly),"sec src");sf.write("charisma");sf.close();
      long long secSrcId=0;
      const auto secHash=QCryptographicHash::hash("charisma",QCryptographicHash::Sha256).toHex().toStdString();
      check(ds.importPreparedFile(utf8(secSrc),utf8(secSrc),utf8(secSrc),secHash,secParsed,secSrcId,error),error);
      std::vector<DataEntry> allH;check(ds.listData("horizons",0,allH,error)&&allH.size()==5,error);
      SeismicHorizon loadedSec;check(ds.readHorizon(allH.back().id,0,1,loadedSec,error),error);
      check(loadedSec.level==2&&loadedSec.parentTop=="70"&&loadedSec.parentBottom=="72"&&loadedSec.sourceIndex==1,"secondary metadata persisted");
      SeismicStratigraphyBuildOptions bopt;bopt.schemeId="l1-only";bopt.materializeWellTracks=false;
      SeismicStratigraphyBuildReport brep;
      check(ds.buildSeismicStratigraphicFramework(bopt,brep,error),error);
      check(brep.horizonCount==4,"buildSeismicStratigraphicFramework excludes secondary horizons");
      SectionHorizonQuery sq;sq.volumeId=volumeId;sq.undeclaredTimeUnit="ms";sq.undeclaredTimeType="TWT";
      sq.schemeId="default";sq.revision=oldRevision;sq.columns={{100,200,true}};
      sq.includeSecondary=false;
      check(ds.readSectionHorizons(sq,result,error),error);
      check(std::none_of(result.curves.begin(),result.curves.end(),[](const auto& c){return c.level==2;}),"default overlay hides secondary");
      sq.includeSecondary=true;
      check(ds.readSectionHorizons(sq,result,error),error);
      check(std::any_of(result.curves.begin(),result.curves.end(),[](const auto& c){return c.level==2&&c.name=="(70-72)1_charisma";}),"includeSecondary returns secondary curve");
      check(result.bands.size()==1,"secondary does not invent extra L1 bands");
    }
    std::cout<<"section horizon overlays: order, gaps, signed time, units, scheme revisions, cancellation and readonly metadata passed\n";
    return 0;
  }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
