#include "paleo_data/vdb_field_catalog.h"
#include <array>
#include <iostream>
#include <string>

using namespace paleo::data;
namespace {
void csv(std::string_view value){
    std::cout<<'"';
    for(char ch:value){
        if(ch=='"')std::cout<<'"';
        std::cout<<ch;
    }
    std::cout<<'"';
}
template<class... Fields>void row(const Fields&... fields){
    bool first=true;
    auto cell=[&](std::string_view value){
        if(!first)std::cout<<',';
        first=false;csv(value);
    };
    (cell(fields),...);
    std::cout<<'\n';
}
}
int main(){
    constexpr std::array direction{"软件下载","场景推送","软件上传"};
    constexpr std::array format{"待确认","JSON","LAS","SEG-Y","原始 LAS","原始 SEG-Y"};
    constexpr std::array status{"模型已定义","原件内字段","方向格式待确认","缺少数据集编码",
                                 "本地交换元数据","线路字段待确认","需明确值域或单位","输入无效"};
    std::cout<<"\xEF\xBB\xBF";
    row("附件 A01 行号","数据组","数据集编码","字段","本地成员","附件 A01 编码","附件 A02 字段",
        "附件 A01 单位","场景表","场景字段","方向","文件格式","字段映射判定","目录版本");
    for(const auto& dataset:vdbDatasets()){
        for(const auto& field:vdbFields(dataset)){
            std::string wire;
            for(const auto& standard:vdbStandardFields(dataset)){
                if(standard.projectRow!=field.projectRow)continue;
                if(!wire.empty())wire+=" / ";
                wire+=standard.code;
            }
            for(size_t i=0;i<direction.size();++i){
                const auto choice=vdbFieldDirection(field.projectRow,static_cast<VdbDirection>(i));
                row(std::to_string(field.projectRow),dataset.name,dataset.typeCode,field.label,field.modelMember,
                    field.projectCode,wire,field.unit,field.sceneTable,field.sceneField,direction.at(i),
                    format.at(size_t(choice.declaredFormat)),status.at(size_t(choice.status)),VdbFieldCatalogVersion);
            }
        }
    }
    return std::cout.good()?0:1;
}
