#include "transport_test_fixture.h"
#include <QProcess>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>
#include <QStandardPaths>

namespace {
void makeIdentities(const QString& tool,const QString& directory) {
    auto run=[&](QStringList args){
        QProcess p;p.setWorkingDirectory(directory);p.start(tool,args);
        if(!p.waitForFinished(30000) || p.exitCode()!=0)throw std::runtime_error("Unable to generate transient TLS fixture certificates");
    };
    auto root=[&](const QString& name,const QString& san){
        QStringList args{"req","-x509","-newkey","rsa:2048","-nodes","-days","2","-sha256","-subj","/CN="+name,
            "-keyout",name+".key","-out",name+".crt","-addext","basicConstraints=critical,CA:TRUE"};
        if(!san.isEmpty())args<<"-addext"<<"subjectAltName="+san;
        run(args);
    };
    root("test","IP:127.0.0.1");root("other","IP:127.0.0.1");root("dns","DNS:localhost");root("site",{});
    auto sign=[&](const QString& name,const QString& issuer,QByteArray extensions){
        run({"req","-new","-newkey","rsa:2048","-nodes","-subj","/CN="+name,"-keyout",name+".key","-out",name+".csr"});
        QFile cfg(directory+"/"+name+".ext");demand(cfg.open(QIODevice::WriteOnly),"TLS fixture extension file");
        cfg.write(extensions);cfg.close();
        run({"x509","-req","-in",name+".csr","-CA",issuer+".crt","-CAkey",issuer+".key","-CAcreateserial",
            "-days","2","-sha256","-extfile",name+".ext","-out",name+".crt"});
    };
    sign("issuer","site","basicConstraints=critical,CA:TRUE,pathlen:0\nkeyUsage=critical,keyCertSign,cRLSign\n");
    sign("server","issuer","basicConstraints=critical,CA:FALSE\nkeyUsage=digitalSignature,keyEncipherment\nextendedKeyUsage=serverAuth\nsubjectAltName=IP:127.0.0.1\n");
}
class SecureServer:public QTcpServer{
    QSslCertificate cert_; QSslKey key_;
    void incomingConnection(qintptr descriptor)override{
        auto* socket=new QSslSocket(this);
        if(!socket->setSocketDescriptor(descriptor)){delete socket;return;}
        auto config=socket->sslConfiguration();
        config.setLocalCertificate(cert_);config.setPrivateKey(key_);config.setPeerVerifyMode(QSslSocket::VerifyNone);
        socket->setSslConfiguration(config);
        QObject::connect(socket,&QSslSocket::readyRead,socket,[this,socket]{
            QByteArray data=socket->property("request").toByteArray()+socket->readAll();
            socket->setProperty("request",data);
            if(!data.contains("\r\n\r\n"))return;
            if(data.toLower().contains("\r\nticket: fixture-ticket\r\n"))++tickets;
            socket->write(success(QJsonArray{}));socket->disconnectFromHost();
        });
        QObject::connect(socket,&QSslSocket::disconnected,socket,&QObject::deleteLater);
        socket->startServerEncryption();
    }
public:
    int tickets=0;
    SecureServer(const QString& dir,const QString& identity){
        QFile c(dir+"/"+identity+".crt"),k(dir+"/"+identity+".key");
        demand(c.open(QIODevice::ReadOnly)&&k.open(QIODevice::ReadOnly),"Invalid TLS fixture identity");
        cert_=QSslCertificate(&c);key_=QSslKey(&k,QSsl::Rsa);
        demand(!cert_.isNull()&&!key_.isNull()&&listen(QHostAddress::LocalHost),"TLS fixture listen failed");
    }
};
void exercise(const QString& dir,const QString& identity,const QString& anchor,bool site,bool shouldPass){
    Fixture helper;
    SecureServer server(dir,identity);
    auto settings=helper.settings();
    settings.trust=site?TrustMode::SiteHttps:TrustMode::DevelopmentHttps;
    settings.expectedBaseUrl="https://127.0.0.1:"+std::to_string(server.serverPort())+"/vdb";
    settings.trustAnchorFile=(dir+"/"+anchor+".crt").toStdString();
    settings.intermediateCaFile=(dir+"/issuer.crt").toStdString();
    helper.login(QString::fromStdString(settings.expectedBaseUrl));
    auto transport=TransportFixture::create(settings,helper.port());
    transport->authenticate();
    try{transport->sources();demand(shouldPass,"Unexpected TLS acceptance");}
    catch(const TransportError& e){
        if(shouldPass||e.kind()!=TransportFailure::Configuration)throw;
    }
    demand(server.tickets==int(shouldPass),"Ticket transmitted outside configured TLS trust");helper.verify();
}
}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);
    const auto openssl=argc>1?QString::fromLocal8Bit(argv[1]):QStandardPaths::findExecutable("openssl");
    if(openssl.isEmpty()){std::cerr<<"Transient certificate generation requires openssl\n";return 77;}
    try{
        QTemporaryDir temp;demand(temp.isValid(),"TLS temp directory");makeIdentities(openssl,temp.path());
        exercise(temp.path(),"test","test",false,true);
        exercise(temp.path(),"test","other",false,false);
        exercise(temp.path(),"dns","dns",false,false);
#ifdef Q_OS_WIN
        // TLS peer sends the leaf only. The site issuer is available as a local path-building certificate.
        exercise(temp.path(),"server","site",true,true);
        exercise(temp.path(),"server","other",true,false);
#endif
        return 0;
    }catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
}
