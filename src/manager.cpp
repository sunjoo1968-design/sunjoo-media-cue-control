#include <future>
#include "manager-media.hpp"
#include <QFileInfo>
// Copyright (C) 2026 SunjooAn. SPDX-License-Identifier: GPL-2.0-or-later.
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <QApplication>
#include <QDialog>
#include <QCheckBox>
#include <QComboBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>
#include <QSet>
#include <QScrollBar>
#include <QMap>
#include <atomic>
#include <cstring>

namespace {
constexpr auto filterId="sunjoo_media_cue_control";
constexpr auto title="SJ-Media Cue";
constexpr auto setting="sunjoo_media_cue_auto";
using Id=QByteArray;
bool media(obs_source_t *s){
 return s&&!obs_source_removed(s)&&!strcmp(obs_source_get_unversioned_id(s),"ffmpeg_source");
}
bool local(obs_source_t *s){
 auto *d=obs_source_get_settings(s);
 bool ok=obs_data_get_bool(d,"is_local_file")&&*obs_data_get_string(d,"local_file");
 obs_data_release(d);return ok;
}
struct Filters {
 QList<obs_source_t*> list;
 explicit Filters(obs_source_t *s){
  obs_source_enum_filters(s,[](obs_source_t*,obs_source_t *f,void *p){
   if(!strcmp(obs_source_get_unversioned_id(f),filterId))
    static_cast<Filters*>(p)->list.append(obs_source_get_ref(f));
  },this);
 }
 ~Filters(){for(auto *f:list)obs_source_release(f);}
};
enum Result {Skipped,Done,Failed};
Result change(const Id &id,bool remove){
 auto *s=obs_get_source_by_uuid(id.constData());
 Result result=Skipped;
 if(media(s)&&!obs_source_active(s)){
  Filters existing(s);
  if(remove&&!existing.list.isEmpty()){
   for(auto *f:existing.list)obs_source_filter_remove(s,f);
   result=Filters(s).list.isEmpty()?Done:Failed;
  }else if(!remove&&existing.list.isEmpty()&&local(s)){
   QString name=title;
   for(int i=2;;++i){
    auto *other=obs_source_get_filter_by_name(s,name.toUtf8().constData());
    if(!other)break;
    obs_source_release(other);name=QString("%1 (%2)").arg(title).arg(i);
   }
   auto *f=obs_source_create_private(filterId,name.toUtf8().constData(),nullptr);
   if(f&&!obs_source_active(s)){
    obs_source_filter_add(s,f);
    result=obs_filter_get_parent(f)==s?Done:Failed;
   }else if(!f)result=Failed;
   obs_source_release(f);
  }
 }
 obs_source_release(s);return result;
}
struct Row {QString path,name;QStringList scenes;QSet<Id> roots;bool applied=false,live=false,error=false,valid=false;};
struct Scan {
 QMap<Id,Row> rows;
 QMap<Id,QString> scenes;
 QSet<obs_scene_t*> visited;
 Id root;
 void walk(obs_scene_t *scene){
  if(!scene||visited.contains(scene))return;
  visited.insert(scene);
  obs_scene_enum_items(scene,[](obs_scene_t*,obs_sceneitem_t *item,void *data){
   auto &scan=*static_cast<Scan*>(data);
   auto *s=obs_sceneitem_get_source(item);
   if(media(s)){
    auto &r=scan.rows[obs_source_get_uuid(s)];
    if(!r.roots.contains(scan.root)){r.roots.insert(scan.root);r.scenes<<scan.scenes.value(scan.root);}
   }else scan.walk(obs_sceneitem_is_group(item)?obs_sceneitem_group_get_scene(item):obs_scene_from_source(s));
   return true;
  },this);
 }
 Scan(){
  obs_frontend_source_list list={};
  obs_frontend_get_scenes(&list);
  for(size_t i=0;i<list.sources.num;++i){
   auto *s=list.sources.array[i];root=obs_source_get_uuid(s);scenes[root]=obs_source_get_name(s);
   visited.clear();walk(obs_scene_from_source(s));
  }
  obs_frontend_source_list_free(&list);
  for(auto i=rows.begin();i!=rows.end();){
   auto *s=obs_get_source_by_uuid(i.key().constData());
   if(!media(s)){obs_source_release(s);i=rows.erase(i);continue;}
   i->name=obs_source_get_name(s);i->live=obs_source_active(s);i->valid=local(s);i->error=obs_source_media_get_state(s)==OBS_MEDIA_STATE_ERROR;
   if(i->valid){
    auto *settings=obs_source_get_settings(s);
    i->path=QString::fromUtf8(obs_data_get_string(settings,"local_file"));
    obs_data_release(settings);
   }
   i->applied=!Filters(s).list.isEmpty();obs_source_release(s);++i;
  }
 }
};
extern QSet<Id> pending;
std::atomic<bool> automatic{false},ready{false};
std::atomic<unsigned> generation{0};
struct Dialog;
QPointer<QDialog> window;
QObject *dispatcher=nullptr;
struct Dialog:QDialog {
 QComboBox *scope=new QComboBox;
 QLineEdit *search=new QLineEdit;
 QListWidget *scenes=new QListWidget;
 QTreeWidget *tree=new QTreeWidget;
 QCheckBox *missing=new QCheckBox("미적용만 표시"),*autoBox=new QCheckBox("새 로컬 미디어에 자동 적용");
 QLabel *summary=new QLabel,*status=new QLabel;
 QPushButton *apply=new QPushButton("선택 필터 적용"),*remove=new QPushButton("선택 필터 제거");
 QSet<Id> selected;
 QList<Id> queue;
 QSet<Id> retry;
 QStringList errors;
 bool busy=false,removing=false;
 int done=0,skipped=0,failed=0;
 QTimer poll,countdown,initialScan;
 QMap<Id,uint64_t> endedAt;
 void refreshTime(){
  if(!isVisible()||busy)return;
  QSignalBlocker block(tree);
  for(int i=0;i<tree->topLevelItemCount();++i){
   auto *row=tree->topLevelItem(i);
   if(!row->data(0,Qt::UserRole+1).toBool())continue;
   auto *s=obs_get_source_by_uuid(row->data(0,Qt::UserRole).toByteArray().constData());
   long long ms=-1,warn=10,red=5;bool flash=false;
   const auto id=row->data(0,Qt::UserRole).toByteArray();
   if(s&&obs_source_active(s)){
    Filters filters(s);
    for(auto *f:filters.list)if(obs_source_enabled(f)){
     calldata_t cd={};
     if(proc_handler_call(obs_source_get_proc_handler(f),"sj_remaining",&cd)){
      ms=calldata_int(&cd,"ms");warn=calldata_int(&cd,"warning");
      red=calldata_int(&cd,"critical");flash=calldata_bool(&cd,"flash");
     }
     calldata_free(&cd);break;
    }
   }
   obs_source_release(s);
   auto sec=(ms+999)/1000;
   row->setText(3,ms<0?QString():QString("%1:%2").arg(sec/60).arg(sec%60,2,10,QChar('0')));
   const bool urgent=red>0&&ms>=0&&ms<=red*1000;
   const bool early=warn>0&&ms>=0&&ms<=warn*1000;
   const auto now=obs_get_video_frame_time()/1000000;
   if(ms!=0||!flash)endedAt.remove(id);
   else if(!endedAt.contains(id))endedAt.insert(id,now);
   const auto elapsed=now-endedAt.value(id,now);
   const bool pulse=flash&&ms==0&&elapsed<3000&&elapsed%1000<500;
   row->setForeground(3,pulse?QBrush(Qt::white):urgent?QBrush(QColor("#ff5858")):early?QBrush(QColor("#ffcc42")):QBrush());
   row->setBackground(3,pulse?QBrush(QColor("#ad2020")):QBrush());
  }
 }
 explicit Dialog(QWidget *parent):QDialog(parent){
  setObjectName("cueManager");setWindowTitle("SJ-Media Cue 일괄 관리");
  setAttribute(Qt::WA_DeleteOnClose);resize(800,540);
  auto *box=new QVBoxLayout(this);box->setSpacing(10);
  auto *bar=new QHBoxLayout;box->addLayout(bar);
  scope->addItems({"전체 장면","현재 프리뷰 장면","선택한 장면"});
  search->setPlaceholderText("미디어 소스 또는 장면 검색");search->setClearButtonEnabled(true);
  auto *refresh=new QPushButton("새로고침");
  bar->addWidget(scope);bar->addWidget(search,1);bar->addWidget(refresh);
  scenes->setMaximumHeight(112);scenes->hide();box->addWidget(scenes);
  auto *tools=new QHBoxLayout;box->addLayout(tools);
  auto *all=new QPushButton("표시 항목 전체 선택"),*none=new QPushButton("선택 해제");
  all->setObjectName("cueAll");apply->setObjectName("cueApply");remove->setObjectName("cueRemove");autoBox->setObjectName("cueAuto");
  tools->addWidget(all);tools->addWidget(none);tools->addWidget(missing);tools->addStretch();
  tools->addWidget(new QLabel("프로그램 출력 중인 소스는 보호됩니다."));
  tree->setHeaderLabels({"미디어 소스","사용 장면","필터 상태","남은 시간"});tree->setRootIsDecorated(false);
  tree->setAlternatingRowColors(true);tree->setUniformRowHeights(true);
  tree->header()->setStretchLastSection(false);
  for(int i=0;i<2;++i)tree->header()->setSectionResizeMode(i,QHeaderView::Stretch);
  tree->setColumnWidth(2,180);box->addWidget(tree,1);
  box->addWidget(summary);box->addWidget(status);
  autoBox->setChecked(automatic);autoBox->setToolTip("현재 장면 모음에 저장합니다. 출력 중인 소스는 제외합니다.");
  auto *bottom=new QHBoxLayout;box->addLayout(bottom);
  auto *close=new QPushButton("닫기");
  bottom->addWidget(autoBox);bottom->addStretch();bottom->addWidget(new QLabel("<small>SunjooAn · " FILTER_VERSION "</small>"));bottom->addWidget(remove);bottom->addWidget(apply);bottom->addWidget(close);
  connect(close,&QPushButton::clicked,this,&QDialog::close);
  connect(autoBox,&QCheckBox::toggled,this,[](bool on){automatic=on;++generation;pending.clear();obs_frontend_save();});
  connect(scope,&QComboBox::currentIndexChanged,this,[this](int n){scenes->setVisible(n==2);reload();});
  connect(refresh,&QPushButton::clicked,this,[this]{reload();});
  connect(scenes,&QListWidget::itemChanged,this,[this]{QTimer::singleShot(0,this,[this]{reload();});});
  connect(search,&QLineEdit::textChanged,this,[this]{reload();});
  connect(missing,&QCheckBox::toggled,this,[this]{reload();});
  connect(tree,&QTreeWidget::itemChanged,this,[this](QTreeWidgetItem *item,int){
   auto key=item->data(0,Qt::UserRole).toByteArray();
   if(item->checkState(0)==Qt::Checked)selected.insert(key);else selected.remove(key);
   counts();
  });
  connect(all,&QPushButton::clicked,this,[this]{choose(true);});
  connect(none,&QPushButton::clicked,this,[this]{choose(false);});
  connect(apply,&QPushButton::clicked,this,[this]{start(false);});
  connect(remove,&QPushButton::clicked,this,[this]{start(true);});
  connect(&poll,&QTimer::timeout,this,[this]{if(isVisible()&&!busy)reload();});
  connect(&initialScan,&QTimer::timeout,this,[this]{
   if(!fileCheck.valid()||fileCheck.wait_for(std::chrono::seconds(0))==std::future_status::ready){
    initialScan.stop();if(!busy&&isVisible())reload();
   }
  });
  connect(&countdown,&QTimer::timeout,this,[this]{refreshTime();});countdown.start(250);poll.start(1500);reload();
 }
 void choose(bool on){
  QSignalBlocker block(tree);selected.clear();
  for(int i=0;i<tree->topLevelItemCount();++i){
   auto *item=tree->topLevelItem(i);if(item->isDisabled())continue;
   item->setCheckState(0,on?Qt::Checked:Qt::Unchecked);
   if(on)selected.insert(item->data(0,Qt::UserRole).toByteArray());
  }
  counts();
 }
 void counts(){
  int found=0,add=0,del=0;
  for(int i=0;i<tree->topLevelItemCount();++i){
   auto *item=tree->topLevelItem(i);bool has=item->data(0,Qt::UserRole+1).toBool();
   if(has)++found;
   if(item->checkState(0)==Qt::Checked){if(has)++del;else ++add;}
  }
  int total=tree->topLevelItemCount();
  summary->setText(QString("표시 %1    적용 %2    미적용 %3    선택 %4").arg(total).arg(found).arg(total-found).arg(add+del));
  apply->setEnabled(!busy&&add);remove->setEnabled(!busy&&del);
 }
 std::future<cue_list::Files> fileCheck;
 cue_list::Files files;
 void reload(){
  if(busy)return;
  Scan scan;QSet<Id> roots;
  if(fileCheck.valid()&&fileCheck.wait_for(std::chrono::seconds(0))==std::future_status::ready)
   files=fileCheck.get();
  if(!fileCheck.valid()){
   QSet<QString> paths;
   for(const auto &row:scan.rows)if(!row.path.isEmpty()&&!cue_list::audioExtension(row.path))paths.insert(row.path);
   for(const auto &path:paths)if(!files.contains(path)){initialScan.start(60);break;}
   if(!paths.isEmpty())fileCheck=std::async(std::launch::async,[paths,previous=files]{
    return cue_list::inspect(paths,previous);
   });
  }
  for(int i=0;i<scenes->count();++i)if(scenes->item(i)->checkState()==Qt::Checked)roots.insert(scenes->item(i)->data(Qt::UserRole).toByteArray());
  QSignalBlocker guard(scenes),block(tree);
  int old=scenes->verticalScrollBar()->value();scenes->clear();
  for(auto i=scan.scenes.begin();i!=scan.scenes.end();++i){
   auto *item=new QListWidgetItem(i.value(),scenes);item->setData(Qt::UserRole,i.key());
   item->setCheckState(roots.contains(i.key())?Qt::Checked:Qt::Unchecked);
  }
  scenes->sortItems();scenes->verticalScrollBar()->setValue(old);
  if(scope->currentIndex()==1){
   roots.clear();
   auto *s=obs_frontend_preview_program_mode_active()?obs_frontend_get_current_preview_scene():obs_frontend_get_current_scene();
   if(s)roots.insert(obs_source_get_uuid(s));obs_source_release(s);
  }
  old=tree->verticalScrollBar()->value();tree->clear();QSet<Id> keep;
  const auto query=search->text().trimmed();
  for(auto i=scan.rows.begin();i!=scan.rows.end();++i){
   if(!i->path.isEmpty()&&(cue_list::audioExtension(i->path)||!files.contains(i->path)||files.value(i->path).audio))continue;
   if(scope->currentIndex()&&!i->roots.intersects(roots))continue;
   if(missing->isChecked()&&i->applied)continue;
   QString names=i->scenes.join(", ");
   if(!query.isEmpty()&&!names.contains(query,Qt::CaseInsensitive)&&!i->name.contains(query,Qt::CaseInsensitive))continue;
   QString state=i->applied?"적용됨":i->valid?"미적용":"로컬 파일 없음";
   if(files.contains(i->path)&&files.value(i->path).size<0)state+=" · 파일 접근 불가";
   else if(i->error)state+=" · 파일/디코더 오류";
   if(i->live)state+=" · 출력 보호";
   auto *item=new QTreeWidgetItem(tree,{i->name,names,state});
   item->setToolTip(1,names);item->setData(0,Qt::UserRole,i.key());item->setData(0,Qt::UserRole+1,i->applied);
   bool locked=i->live||(!i->valid&&!i->applied);
   if(!locked&&selected.contains(i.key()))keep.insert(i.key());
   item->setCheckState(0,keep.contains(i.key())?Qt::Checked:Qt::Unchecked);item->setDisabled(locked);
  }
  selected=keep;tree->sortItems(0,Qt::AscendingOrder);tree->verticalScrollBar()->setValue(old);refreshTime();counts();
 }
 void start(bool del){
  if(busy||selected.isEmpty())return;
  const auto ids=selected.values();
  QPointer<QDialog> guard(this);
  if(del&&QMessageBox::question(this,"SJ-Media Cue 제거","선택한 소스의 SJ-Media Cue과 저장된 In/Out 설정을 제거합니다. 공유 장면에도 반영됩니다. 계속할까요?",QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
  if(!guard||!ready)return;
  retry.clear();errors.clear();status->setToolTip({});
  queue=ids;busy=true;removing=del;done=skipped=failed=0;
  setEnabled(false);counts();step();
 }
 void step(){
  for(int i=0;i<4&&!queue.isEmpty();++i){
   const auto id=queue.takeFirst();
   auto r=change(id,removing);
   if(r==Done)++done;else if(r==Skipped)++skipped;else {
    ++failed;retry.insert(id);
    auto *source=obs_get_source_by_uuid(id.constData());
    const QString label=source?QString::fromUtf8(obs_source_get_name(source)):QString::fromUtf8(id);
    obs_source_release(source);
    errors.append(label+(removing?" — 필터 제거 확인 실패":" — 필터 생성 또는 연결 실패"));
   }
  }
  status->setText(QString("%1   성공 %2   제외 %3   실패 %4   남음 %5").arg(removing?"제거":"적용").arg(done).arg(skipped).arg(failed).arg(queue.size()));
  if(!queue.isEmpty()){QTimer::singleShot(35,this,[this]{step();});return;}
  if(failed){
   status->setToolTip(errors.join("\n").toHtmlEscaped().replace("\n","<br>"));
   status->setText(status->text()+" · 실패 항목 재선택 (마우스를 올려 확인)");
  }
  busy=false;setEnabled(true);selected=retry;reload();if(done)obs_frontend_save();
 }
};
QSet<Id> pending;
QSet<Id> requested;
bool scheduled=false;
void processNew(){
 scheduled=false;
 bool changed=false;
 for(int i=0;i<4&&!requested.isEmpty();++i){
  auto id=*requested.constBegin();requested.remove(id);
  if(!automatic||!ready||!pending.contains(id))continue;
  auto *s=obs_get_source_by_uuid(id.constData());
  bool available=media(s)&&local(s)&&!obs_source_active(s);
  if(!media(s)||available)pending.remove(id);
  obs_source_release(s);
  if(available&&change(id,false)==Done)changed=true;
 }
 if(changed)obs_frontend_save();
 if(!requested.isEmpty()&&!scheduled){scheduled=true;QTimer::singleShot(35,dispatcher,processNew);}
}
void signal(void *data,calldata_t *args){
 if(!automatic||!ready)return;
 auto *s=static_cast<obs_source_t*>(calldata_ptr(args,"source"));
 if(!media(s))return;
 Id id=obs_source_get_uuid(s);unsigned epoch=generation.load();bool created=data!=nullptr;
 QMetaObject::invokeMethod(dispatcher,[id,epoch,created]{
  if(epoch!=generation||!ready||!automatic)return;
  if(created)pending.insert(id);
  if(!pending.contains(id))return;
  requested.insert(id);
  if(!scheduled){scheduled=true;QTimer::singleShot(300,dispatcher,processNew);}
 },Qt::QueuedConnection);
}
void save(obs_data_t *d,bool saving,void*){
 if(saving)obs_data_set_bool(d,setting,automatic.load());
 else automatic=obs_data_get_bool(d,setting);
}
void event(obs_frontend_event e,void*){
 if(e==OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING||e==OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP||e==OBS_FRONTEND_EVENT_EXIT){
  ready=false;++generation;pending.clear();requested.clear();delete window.data();
  if(e==OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP)automatic=false;
 }
 if(e==OBS_FRONTEND_EVENT_FINISHED_LOADING||e==OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED)ready=true;
}
void hooks(bool on){
 auto *h=obs_get_signal_handler();
 for(auto key:{"source_create","source_update","source_deactivate","source_remove"}){
  void *tag=!strcmp(key,"source_create")?dispatcher:nullptr;
  if(on)signal_handler_connect(h,key,signal,tag);else signal_handler_disconnect(h,key,signal,tag);
 }
}
}
void cue_manager_load(){
 if(!qobject_cast<QApplication*>(QCoreApplication::instance())||!obs_frontend_get_main_window())return;
 dispatcher=new QObject;
 hooks(true);obs_frontend_add_save_callback(save,nullptr);obs_frontend_add_event_callback(event,nullptr);
 obs_frontend_add_tools_menu_item(title,[](void*){
  if(!window)window=new Dialog(static_cast<QWidget*>(obs_frontend_get_main_window()));
  window->show();window->raise();window->activateWindow();
 },nullptr);
}
void cue_manager_unload(){
 if(!dispatcher)return;
 ready=false;hooks(false);obs_frontend_remove_save_callback(save,nullptr);obs_frontend_remove_event_callback(event,nullptr);
 delete window.data();delete dispatcher;dispatcher=nullptr;
}
