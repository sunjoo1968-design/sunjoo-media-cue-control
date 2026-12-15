// Copyright (C) 2026 SunjooAn. SPDX-License-Identifier: GPL-2.0-or-later.
#pragma once
#include <QFileInfo>
#include <QDateTime>
#include <QSet>
#include <QMap>
extern "C" {
#include <libavformat/avformat.h>
}

namespace cue_list {
inline bool audioExtension(const QString &path){
 static const QSet<QString> audio={"mp3","wav","wave","flac","aac","m4a","m4b","wma","aif","aiff","aifc","opus","oga","ape","ac3","eac3","dts","mka","alac","amr","caf","au","mp2","wv","dsf","dff"};
 return audio.contains(QFileInfo(path).suffix().toLower());
}
inline bool audioOnly(const QString &path){
 AVFormatContext *ctx=nullptr;
 AVDictionary *options=nullptr;
 av_dict_set(&options,"protocol_whitelist","file",0);
 av_dict_set(&options,"format_whitelist","mov,mp4,m4a,3gp,3g2,mj2,matroska,webm,ogg,avi,asf,mpeg,mpegts,flv,mp3,wav,flac,aac,ac3,aiff,wv,ape",0);
 const int result=avformat_open_input(&ctx,path.toUtf8().constData(),nullptr,&options);
 av_dict_free(&options);
 if(result<0)return false; // Keep unreadable sources visible for diagnostics.
 bool audio=false,video=false;
 for(unsigned i=0;i<ctx->nb_streams;++i){
  const auto *s=ctx->streams[i];
  if(s->codecpar->codec_type==AVMEDIA_TYPE_AUDIO)audio=true;
  if(s->codecpar->codec_type==AVMEDIA_TYPE_VIDEO&&!(s->disposition&AV_DISPOSITION_ATTACHED_PIC))video=true;
 }
 avformat_close_input(&ctx);
 return audio&&!video;
}
struct Entry {qint64 size=-1,modified=0;bool audio=false;};
using Files=QMap<QString,Entry>;
inline Files inspect(const QSet<QString> &paths,const Files &previous){
 Files next;
 for(const auto &path:paths){
  QFileInfo file(path);
  Entry e;
  if(file.isFile()){
   e.size=file.size();e.modified=file.lastModified().toMSecsSinceEpoch();
   const auto old=previous.value(path);
   e.audio=e.size==old.size&&e.modified==old.modified?old.audio:audioOnly(path);
  }
  next.insert(path,e);
 }
 return next;
}
}
