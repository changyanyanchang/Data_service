#pragma once
#include "test_agent_factory.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QUrlQuery>
#include <deque>
#include <functional>
#include <iostream>

using namespace paleo::data::vdb;
static void demand(bool value,const char* message) {
    if (!value) throw std::runtime_error(message);
}
struct Request {
    QByteArray verb, target, body;
    QMap<QByteArray,QByteArray> headers;
    QJsonObject object() const { return QJsonDocument::fromJson(body).object(); }
    QJsonArray array() const { return QJsonDocument::fromJson(body).array(); }
};
using Check=std::function<void(const Request&)>;
struct Exchange { QByteArray verb, target, response; Check check; bool stall=false; };
static QByteArray response(QByteArray body,QByteArray headers={},QByteArray status="200 OK") {
    return "HTTP/1.1 "+status+"\r\nConnection: close\r\nContent-Length: "+QByteArray::number(body.size())+
        "\r\n"+headers+"\r\n"+body;
}
static QByteArray success(QJsonValue value) {
    return response(QJsonDocument(QJsonObject{{"code",0},{"data",value},{"msg",""}}).toJson(QJsonDocument::Compact),
        "Content-Type: application/json\r\n");
}
class Fixture {
    QTcpServer server_;
    std::deque<Exchange> expected_;
    QString error_;
    void handle(QTcpSocket* socket) {
        auto* buffer=new QByteArray;
        QObject::connect(socket,&QObject::destroyed,[buffer]{delete buffer;});
        QObject::connect(socket,&QTcpSocket::readyRead,socket,[this,socket,buffer] {
            *buffer+=socket->readAll();
            const auto split=buffer->indexOf("\r\n\r\n");
            if (split<0 || socket->property("consumed").toBool()) return;
            Request r;
            auto lines=buffer->first(split).split('\n');
            const auto requestLine=lines.takeFirst().trimmed().split(' ');
            r.verb=requestLine.value(0);r.target=requestLine.value(1);
            for(const auto& line:lines) {
                auto colon=line.indexOf(':');
                if (colon>=0) r.headers.insert(line.first(colon).trimmed().toLower(),line.mid(colon+1).trimmed());
            }
            const auto length=r.headers.value("content-length").toLongLong();
            if(buffer->size()<split+4+length)return;
            r.body=buffer->mid(split+4,length);
            socket->setProperty("consumed",true);
            try {
                demand(!expected_.empty(),"Unexpected HTTP request");
                auto e=std::move(expected_.front());expected_.pop_front();
                if(e.verb!=r.verb || e.target!=r.target) throw std::runtime_error("Unexpected endpoint "+r.target.toStdString());
                if (r.target=="/getTicket" || r.target=="/decryptTicket") demand(!r.headers.contains("ticket"),"Ticket header sent to helper");
                else demand(r.headers.value("ticket")=="fixture-ticket","Missing Ticket header");
                if(e.check)e.check(r);
                if(e.stall)return;
                socket->write(e.response);
            } catch(const std::exception& e) {
                error_=e.what();socket->write(response("{}","","500 Internal Server Error"));
            }
            socket->disconnectFromHost();
        });
        QObject::connect(socket,&QTcpSocket::disconnected,socket,&QObject::deleteLater);
    }
public:
    Fixture() {
        demand(server_.listen(QHostAddress::LocalHost,0),"Fixture listen failed");
        QObject::connect(&server_,&QTcpServer::newConnection,&server_,[this]{
            while(server_.hasPendingConnections())handle(server_.nextPendingConnection());
        });
    }
    quint16 port() const {return server_.serverPort();}
    std::string base() const {return "http://127.0.0.1:"+std::to_string(port())+"/vdb/prefix";}
    TransportSettings settings() const {
        TransportSettings s;
        s.software="fixture";s.softwareVersion="2.0";s.expectedBaseUrl=base();
        s.trust=TrustMode::DevelopmentHttp;s.inactivityTimeoutMs=1800;
        return s;
    }
    void expect(QByteArray verb,QByteArray path,QByteArray response,Check check={}) {
        expected_.push_back({verb,(path=="/getTicket" || path=="/decryptTicket")?path:"/vdb/prefix"+path,response,std::move(check)});
    }
    void stall(QByteArray verb,QByteArray path) {
        expected_.push_back({verb,(path=="/getTicket" || path=="/decryptTicket")?path:"/vdb/prefix"+path,{}, {},true});
    }
    void login(QString domain={}) {
        if(domain.isEmpty())domain=QString::fromStdString(base());
        expect("POST","/getTicket",success(QJsonObject{{"software","fixture"},{"softwareVersion","2.0"},
            {"domain",domain},{"ticket","fixture-ticket"}}),[](const Request& r){
                demand(r.object()==QJsonObject{{"software","fixture"},{"softwareVersion","2.0"}},"Wrong helper body");
            });
    }
    void verify() const {
        if (!error_.isEmpty()) throw std::runtime_error(error_.toStdString());
        demand(expected_.empty(),"Expected requests missing");
    }
};
