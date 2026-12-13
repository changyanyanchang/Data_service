#include "transport_p.h"
#include <QDir>
#include <QFileInfo>
#include <QHttpMultiPart>
#include <QTemporaryFile>
#include <algorithm>
#include <limits>
#include <set>

namespace paleo::data::vdb {
using namespace wire;
namespace {
class FileSlice final : public QIODevice {
    QFile file_;
    qint64 start_, length_;
public:
    FileSlice(const std::string& path,qint64 total,qint64 start,qint64 length)
        : file_(q(path)),start_(start),length_(length) {
        if (!file_.open(QIODevice::ReadOnly) || file_.size()!=total || !file_.seek(start_) ||
            !open(QIODevice::ReadOnly | QIODevice::Unbuffered))
            throw TransportError(TransportFailure::LocalFile,"Frozen source file changed or cannot be opened");
    }
    qint64 size() const override { return length_; }
    bool seek(qint64 offset) override {
        return offset>=0 && offset<=length_ && file_.seek(start_+offset) && QIODevice::seek(offset);
    }
protected:
    qint64 readData(char* bytes,qint64 max) override {
        const auto count=std::min(max,length_-(file_.pos()-start_));
        return count>0 ? file_.read(bytes,count) : 0;
    }
    qint64 writeData(const char*,qint64) override { return -1; }
};
QHttpPart filePart(const QByteArray& field,const std::string& name,QIODevice& device) {
    QHttpPart part;
    part.setRawHeader("Content-Disposition","form-data; name=\"" + field + "\"; filename=\"" + QByteArray::fromStdString(name) + "\"");
    part.setRawHeader("Content-Type","application/octet-stream");
    part.setBodyDevice(&device);
    return part;
}
QHttpPart valuePart(const QByteArray& name,const QByteArray& value) {
    QHttpPart part;
    part.setRawHeader("Content-Disposition","form-data; name=\""+name+"\"");
    part.setBody(value);
    return part;
}
int partCount(qint64 total,qint64 width) {
    require(total>0 && width>0,"Invalid file or part size");
    const auto count=1+(total-1)/width;
    require(count<=std::numeric_limits<int>::max(),"Too many file parts");
    return int(count);
}
void publishNew(QTemporaryFile& file,const QString& target) {
    if (!file.flush()) throw TransportError(TransportFailure::LocalFile,"Failed to flush received file");
    // QTemporaryFile retains its private file handle across close() on Windows.
    // Its rename performs an atomic same-volume, no-replace move.
    if (!file.rename(target))
        throw TransportError(TransportFailure::LocalFile,"Failed to publish received file to a new destination");
    file.setAutoRemove(false);
}
}
DownloadReceipt Transport::download(const std::string& fileId,const std::string& newLocalPath) {
    require(!fileId.empty() && fileId!="." && fileId!=".." && fileId.find_first_of("/\\") == std::string::npos,
            "Invalid file identifier");
    require(!newLocalPath.empty(),"Missing destination file");
    const QFileInfo target(q(newLocalPath));
    if (target.exists()) throw TransportError(TransportFailure::LocalFile,"Download destination already exists");
    QTemporaryFile file(target.absoluteDir().filePath(".vdb-download-XXXXXX"));
    if (!file.open()) throw TransportError(TransportFailure::LocalFile,"Cannot open local download directory");
    auto url=impl_->target("/exchange/downloadFile/" + QUrl::toPercentEncoding(q(fileId)));
    DownloadReceipt receipt;
    impl_->receive(impl_->network.get(impl_->request(url)),&file,&receipt);
    publishNew(file,target.absoluteFilePath());
    return receipt;
}
std::string Transport::upload(const std::string& path,const std::string& name) {
    filename(name);
    QFile file(q(path));
    if (!file.open(QIODevice::ReadOnly)) throw TransportError(TransportFailure::LocalFile,"Cannot open frozen upload");
    const auto first=impl_->multipart ? impl_->multipart->firstMultipartByte : 4000000000LL;
    if (file.size()>=first)
        throw TransportError(TransportFailure::Configuration,"File requires a confirmed multipart upload plan");
    QHttpMultiPart body(QHttpMultiPart::FormDataType);
    body.append(filePart("fileContent",name,file));
    const auto id=impl_->form("/exchange/uploadFile",body);
    check(id.isString() && !id.toString().isEmpty(),"Ordinary upload did not return a file ID");
    return utf(id.toString());
}
void Transport::Impl::ensureMultipart() const {
    if (!multipart) throw TransportError(TransportFailure::Configuration,"Multipart wire contract not confirmed for this environment");
}
MultipartState Transport::multipartState(const std::string& name,std::int64_t total,std::int64_t width,
                                         const std::string& existingFileId) {
    impl_->ensureMultipart();filename(name);
    const auto count=partCount(total,width);
    auto encode=[&](std::int64_t n)->QJsonValue {
        if (impl_->multipart->quoteSizesInInitJson) return QString::number(qint64(n));
        return QJsonValue(qint64(n));
    };
    QJsonObject body{{"fileName",q(name)},{"totalSize",encode(total)},{"partSize",encode(width)}};
    put(body,"fileId",existingFileId);
    const auto o=object(impl_->post("/exchange/getMultipartlargefile",body),"Invalid multipart task");
    MultipartState state;
    state.fileId=field(o,"id");
    check(existingFileId.empty() || existingFileId==state.fileId,"Mismatched resume task");
    check(o.value("isMerge").isBool(),"Missing merge status");
    state.merged=o.value("isMerge").toBool();
    if (!state.merged) {
        std::set<int> numbers;
        for (const auto& v:array(o.value("parts"),"Missing task parts")) {
            const auto p=object(v,"Invalid task part");
            const auto n=integer(p.value("partNumber"),"Invalid part number");
            check(n>=1 && n<=count && numbers.insert(int(n)).second && p.value("uploaded").isBool(),
                  "Invalid or duplicate task part");
            state.parts.push_back({int(n),p.value("uploaded").toBool()});
        }
        check(state.parts.size()==size_t(count),"Incomplete multipart task plan");
    }
    return state;
}
void Transport::uploadPart(const std::string& id,int number,const std::string& path,
                           std::int64_t total,std::int64_t width) {
    impl_->ensureMultipart();
    require(!id.empty() && number>=1 && number<=partCount(total,width),"Invalid multipart selection");
    const qint64 offset=qint64(number-1)*width;
    const auto length=std::min<std::int64_t>(width,total-offset);
    auto name=utf(QFileInfo(q(path)).fileName());
    filename(name);
    FileSlice slice(path,total,offset,length);
    QHttpMultiPart body(QHttpMultiPart::FormDataType);
    body.append(valuePart("fileId",QByteArray::fromStdString(id)));
    body.append(valuePart("partNumber",QByteArray::number(number)));
    body.append(filePart("partData",name,slice));
    impl_->form("/exchange/multipartUploadlargefile",body);
}
void Transport::merge(const std::string& id) {
    impl_->ensureMultipart();require(!id.empty(),"Missing multipart ID");
    impl_->post("/exchange/mergeChunkedfiles",QJsonObject{{"fileId",q(id)}});
}
} // namespace paleo::data::vdb
