#include "../demo/vdb/dataset_picker.h"
#include <QApplication>
#include <array>
#include <iostream>
#include <set>
#include <stdexcept>

using namespace paleo::data;
using namespace paleo::data::vdb;

namespace {
void check(bool condition,const char* message){
    if(!condition)throw std::runtime_error(message);
}

void replayDirectory(VdbDirection direction,const std::set<int>& eligible){
    // Only the public catalogue codes/labels were recorded on manual p. 5.
    // All typeIds, object scopes and metadata in this test are synthetic.
    constexpr std::array observed{1,3,4,5,16,301,302,303,304,305,306,308,313,314,315,316,2201,2205,2206,2208,2216,2217,2268};
    const bool upload=direction==VdbDirection::Upload;
    std::vector<DatasetChoice> choices;
    for(int n:observed){
        DatasetChoice choice;
        choice.typeId=(upload?"local-up-":"local-down-")+std::to_string(n);
        choice.typeCode="VDB_"+std::to_string(n);
        choice.name=n==2201?"地震数据":"合成授权项";
        // Different object keys and metadata across directions must not be conflated.
        choice.botPtsJson=upload?R"({"wellbore":["001"]})":R"({"well":["009"]})";
        choice.metadata={{upload?"wellbore":"well","lab-point",{
            {"OWNER","所属对象","string","",true},{"STYLE","显示样式","string","",false}}}};
        choices.push_back(choice);
    }
    VdbDatasetPicker picker(direction);
    const auto summary=picker.replaceCatalog(choices);
    check(summary==QString("平台授权 23 项，项目可用 %1 项").arg(eligible.size()),"wrong direction-specific count");
    check(picker.count()==24 && picker.currentIndex()==0 && picker.selectedIdentity().isEmpty(),"unexpected initial selection");
    for(int i=0;i<int(observed.size());++i){
        const bool enabled=eligible.contains(observed[i]);
        const int row=i+1;
        check(bool(picker.model()->index(row,0).flags() & Qt::ItemIsEnabled)==enabled,"wrong eligibility for platform dataset");
        // Even direct programmatic selection of a disabled model index cannot return a bindable identity.
        picker.setCurrentIndex(row);
        const auto fields=picker.selectedIdentity();
        const auto& expected=choices[i];
        if(enabled){
            check(fields==QStringList{QString::fromStdString(expected.typeId),QString::fromStdString(expected.typeCode)},
                  "site-issued dataset ID was replaced or mixed across directions");
        }else{
            check(fields.isEmpty(),"unsupported direction returned a binding");
            if(observed[i]==2201)check(picker.currentText().contains("地震数据") && picker.currentText().contains("项目未收录"),
                                       "similar name caused alias to 3D seismic");
        }
        const auto details=picker.selectedDetails();
        check(details.contains(QString::fromStdString(expected.botPtsJson)) &&
              details.contains("必填元数据") && details.contains("lab-point / OWNER") &&
              details.contains("选填元数据") && details.contains("STYLE"),"authorization scope or metadata lost");
    }
    // Another registered software may have a completely different grant.
    picker.replaceCatalog({{"new-site-id","VDB_2067","地震数据体_3D",{},{},{}}});
    picker.setCurrentIndex(1);
    check(picker.count()==2 && picker.selectedIdentity().value(0)=="new-site-id" &&
          picker.selectedDetails().contains("平台未提供"),"new grant retained an older site's choices");
    picker.replaceCatalog({});
    check(picker.count()==1 && picker.currentText()=="平台授权 0 项，项目可用 0 项" &&
          picker.selectedDetails().isEmpty() && picker.selectedIdentity().isEmpty(),"empty grant retained stale selection");
}
}
int main(int argc,char** argv){
    QApplication app(argc,argv);
    try{
        replayDirectory(VdbDirection::Download,{1,3,4,5,16,301,303,308,313,314,315});
        replayDirectory(VdbDirection::Upload,{1,3,4,5,16,301,303,313,315});
        std::cout<<"23 catalogue entries retained in each direction; 11 download and 9 upload choices verified\n";
        return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}
