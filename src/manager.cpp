#include <future>
#include <mutex>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
void cue_clear_priority();
#include "manager-media.hpp"
#include <QFileInfo>
// Copyright (C) 2026 SunjooAn. SPDX-License-Identifier: GPL-2.0-or-later.
#include <obs-module.h>
#include <obs-frontend-api.h>
#include <QApplication>
#include "editor.hpp"
#include <QTabBar>
#include <QScrollArea>
#include <QSpinBox>
#include <QSlider>
#include <QGridLayout>
#include <QDockWidget>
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
#include "list-position.hpp"
#include <QMap>
#include <atomic>
#include <cstring>

namespace {
constexpr auto filterId="sunjoo_media_cue_control";
constexpr auto title="SJ-Media Cue";
constexpr auto setting="sunjoo_media_cue_auto";
using Id=QByteArray;
std::mutex listMutex;
QByteArray savedList;
constexpr auto listKey="sj_media_cue_playlist_v1";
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
QPointer<Dialog> window;
QPointer<QScrollArea> scroller;
constexpr auto dockId="sj-media-cue-manager";
QObject *dispatcher=nullptr;
struct Dialog:QWidget {
 QComboBox *scope=new QComboBox;
 QLineEdit *search=new QLineEdit;
 QListWidget *scenes=new QListWidget;
 QTreeWidget *tree=new QTreeWidget;
 QCheckBox *autoBox=new QCheckBox("새 로컬 미디어에 자동 적용");
 QLabel *selectedCount=new QLabel,*summary=new QLabel,*status=new QLabel;
 QPushButton *apply=new QPushButton("＋ 필터 적용"),*remove=new QPushButton("− 필터 제거");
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
 QTabBar *tabs=new QTabBar;
 QCheckBox *lock=new QCheckBox("방송 잠금");
 QWidget *editArea=new QWidget,*playback=new QWidget;
 QPointer<QWidget> embedded;
 QLabel *target=new QLabel("필터가 적용된 소스를 선택하세요");
 QPushButton *expand=new QPushButton("편집 창"),*nativeApply=new QPushButton("재생 옵션 적용");
 QCheckBox *checks[4]{};
 const char *keys[4]={"looping","hw_decode","clear_on_media_end","linear_alpha"};
 QSpinBox *speed=new QSpinBox;
 Id focusId,filterUuid;
 QMap<Id,QString> paths;
 QString focusPath;
 void resetOptions(){for(auto *c:checks)c->setChecked(false);speed->setValue(100);}
 void clearEditor(){
  delete embedded.data();focusId.clear();filterUuid.clear();focusPath.clear();
  target->setText("필터가 적용된 소스를 선택하세요");expand->setEnabled(false);
 }
 void openEditor(bool separate){
  auto *s=obs_get_source_by_uuid(focusId.constData());
  if(media(s)&&local(s)&&!obs_source_active(s)){
   Filters fs(s);
   auto *settings=obs_source_get_settings(s);
   const char *file=obs_data_get_string(settings,"local_file");
   focusPath=QString::fromUtf8(file);target->setText(obs_source_get_name(s));target->setToolTip(focusPath);
   if(fs.list.isEmpty())target->setText(target->text()+" · 필터 적용 후 구간 편집");
   else{
    auto *f=fs.list.first();filterUuid=obs_source_get_uuid(f);
    auto *d=obs_source_get_settings(f);
    double in=obs_data_get_double(d,"in_seconds"),out=obs_data_get_double(d,"out_seconds");
    obs_data_release(d);
    if(separate)cue_editor_open(f,focusId.constData(),file,in,out);
    else{
     embedded=cue_editor_inline(editArea,f,focusId.constData(),file,in,out);
     editArea->layout()->addWidget(embedded);embedded->show();expand->setEnabled(true);
    }
   }
   obs_data_release(settings);
  }
  obs_source_release(s);
 }
 void applyOptions(){
  if(!ready||busy||lock->isChecked()||selected.isEmpty())return;
  int changed=0;
  const auto ids=selected;
  for(auto &id:ids){
   auto *s=obs_get_source_by_uuid(id.constData());
   if(media(s)&&local(s)&&!obs_source_active(s)){
    auto *current=obs_source_get_settings(s);
    bool same=paths.value(id)==QString::fromUtf8(obs_data_get_string(current,"local_file"));
    obs_data_release(current);
    if(same&&paths.contains(id)&&!obs_source_active(s)){
     auto *patch=obs_data_create();
     for(int n=0;n<4;n++)obs_data_set_bool(patch,keys[n],checks[n]->isChecked());
     obs_data_set_int(patch,"speed_percent",speed->value());
     auto *priv=obs_source_get_private_settings(s);
     obs_data_set_bool(priv,"sj_media_cue_native_end",true);obs_data_release(priv);
     Filters fs(s);
     for(auto *f:fs.list){
      auto *saved=obs_source_get_settings(f);
      obs_data_set_bool(saved,"sj_native_end",true);
      obs_data_set_bool(saved,"loop_setting_migrated",true);
      obs_data_set_bool(saved,"original_clear_on_media_end",checks[2]->isChecked());
      obs_data_release(saved);
     }
     obs_source_update(s,patch);obs_data_release(patch);obs_source_update_properties(s);++changed;
    }
   }
   obs_source_release(s);
  }
  if(changed)obs_frontend_save();
  status->setToolTip({});status->setText(QString("재생 옵션 적용 완료 %1 · 제외 %2").arg(changed).arg(ids.size()-changed));status->show();reload();
 }
 // An ordered list of local source UUIDs. Never rebind missing sources by name.
 QListWidget *rundown=new QListWidget;
 QLabel *health=new QLabel;
 QWidget *listPanel=new QWidget;
 Id primed;
 QSet<Id> lastLive;
 void clearPrime(){primed.clear();cue_clear_priority();}
 void listChanged(){
  if(!ready)return;
  QJsonArray entries;
  for(int i=0;i<rundown->count();++i){
   auto *r=rundown->item(i);
   entries.append(QJsonObject{{"uuid",QString::fromUtf8(r->data(Qt::UserRole).toByteArray())},{"name",r->data(Qt::UserRole+1).toString()}});
  }
  {std::lock_guard<std::mutex> guard(listMutex);savedList=QJsonDocument(entries).toJson(QJsonDocument::Compact);}
  obs_frontend_save();
  reload();
 }
 void appendCue(const Id &id,const QString &name){
  if(id.isEmpty()||rundown->count()>=256)return;
  for(int j=0;j<rundown->count();++j)if(rundown->item(j)->data(Qt::UserRole).toByteArray()==id)return;
  auto *r=new QListWidgetItem(name,rundown);
  r->setData(Qt::UserRole,id);r->setData(Qt::UserRole+1,name);
 }
 void restoreList(){
  rundown->clear();clearPrime();lastLive.clear();
  QByteArray json;
  {std::lock_guard<std::mutex> guard(listMutex);json=savedList;}
  for(auto v:QJsonDocument::fromJson(json).array()){
   auto o=v.toObject();auto id=o["uuid"].toString().toUtf8();
   if(id.size()==36&&!id.contains('\0'))appendCue(id,o["name"].toString().left(256));
  }
 }
 int prime(const Id &id,bool request){
  int result=-2;
  auto *s=obs_get_source_by_uuid(id.constData());
  if(media(s)&&local(s)&&!obs_source_active(s)&&!obs_source_showing(s)){
   Filters filters(s);
   for(auto *filter:filters.list)if(obs_source_enabled(filter)){
    calldata_t cd{};
    calldata_set_bool(&cd,"request",request);
    if(proc_handler_call(obs_source_get_proc_handler(filter),"sj_prime",&cd))result=int(calldata_int(&cd,"state"));
    calldata_free(&cd);break;
   }
  }
  obs_source_release(s);
  return result;
 }
 void updateList(const Scan &scan){
  QSet<Id> live;
  int missing=0,unfiltered=0,checking=0,next=-1;
  for(int i=0;i<rundown->count();++i){
   auto *r=rundown->item(i);auto id=r->data(Qt::UserRole).toByteArray();
   const auto it=scan.rows.constFind(id);
   QString state;
   bool bad=false;
   if(it==scan.rows.cend()){state="소스 누락";bad=true;}
   else{
    r->setData(Qt::UserRole+1,it->name);r->setToolTip(it->path);
    if(!it->valid||cue_list::audioExtension(it->path)){state="로컬 영상 없음";bad=true;}
    else if(!files.contains(it->path)){state="검사 중";++checking;}
    else if(files.value(it->path).size<=0||files.value(it->path).audio||it->error){state="파일 확인 필요";bad=true;}
    else if(it->live){
     state="송출 중";live.insert(id);
     if(!lastLive.contains(id))next=i+1;
    }else if(!it->applied){state="필터 필요";++unfiltered;}
    else if(id==primed){
     const int code=prime(id,false);
     state=code==2?"첫 화면 준비 완료":code==-1?"기본 준비 사용":code==-2?"프리뷰 / 필터 확인":"준비 중";
    }else state="대기";
   }
   if(bad)++missing;
   r->setForeground(bad?QBrush(QColor("#ff917d")):QBrush());
   r->setText(QString("%1. %2 · %3").arg(i+1).arg(r->data(Qt::UserRole+1).toString(),state));
   r->setData(Qt::UserRole+2,!bad&&it!=scan.rows.cend()&&it->applied&&!it->live&&files.contains(it->path));
  }
  lastLive=live;
  health->setText(QString("%1개 · 누락/오류 %2 · 필터 필요 %3 · 검사 중 %4").arg(rundown->count()).arg(missing).arg(unfiltered).arg(checking));
  if(!lock->isChecked()&&next>=0&&next<rundown->count())prepareRow(next);
 }
 void prepareRow(int i){
  auto *r=rundown->item(i);
  if(!r||busy||lock->isChecked())return;
  if(!r->data(Qt::UserRole+2).toBool()){health->setText("로컬 파일과 활성 필터를 확인하세요.");return;}
  auto id=r->data(Qt::UserRole).toByteArray();
  if(prime(id,true)<0){health->setText("프리뷰·송출 중이거나 필터가 비활성 상태입니다.");return;}
  primed=id;rundown->setCurrentRow(i);health->setText("첫 화면 준비 요청 · 재생이나 장면 전환은 하지 않습니다.");
 }
 void buildList(QVBoxLayout *box){
  auto *toggle=new QPushButton("재생 목록  ▸");toggle->setCheckable(true);toggle->setObjectName("cueListToggle");
  box->addWidget(toggle);box->addWidget(listPanel);listPanel->hide();
  auto *col=new QVBoxLayout(listPanel);col->setContentsMargins(0,0,0,0);
  rundown->setObjectName("cuePlaylist");rundown->setMaximumHeight(120);
  health->setObjectName("cueHealth");health->setWordWrap(true);
  col->addWidget(rundown);col->addWidget(health);
  auto *bar=new QHBoxLayout;col->addLayout(bar);
  auto button=[&](const char *id,const char *label,auto fn){
   auto *p=new QPushButton(label);p->setObjectName(id);bar->addWidget(p);
   connect(p,&QPushButton::clicked,this,[this,fn]{if(ready&&!busy&&!lock->isChecked())fn();});
  };
  button("cueEnqueue","선택 추가",[this]{
   for(int i=0;i<tree->topLevelItemCount();++i){
    auto *r=tree->topLevelItem(i);
    if(r->checkState(0)==Qt::Checked)appendCue(r->data(0,Qt::UserRole).toByteArray(),r->text(0));
   }
   listChanged();
  });
  for(int delta:{-1,1})button(delta<0?"cueUp":"cueDown",delta<0?"↑":"↓",[this,delta]{
   int i=rundown->currentRow(),j=i+delta;
   if(i<0||j<0||j>=rundown->count())return;
   rundown->insertItem(j,rundown->takeItem(i));rundown->setCurrentRow(j);listChanged();
  });
  button("cueDrop","목록 제외",[this]{
   auto *r=rundown->takeItem(rundown->currentRow());if(!r)return;
   if(r->data(Qt::UserRole).toByteArray()==primed)clearPrime();
   delete r;listChanged();
  });
  button("cuePrime","선택 준비",[this]{prepareRow(rundown->currentRow());});
  connect(toggle,&QPushButton::toggled,this,[this,toggle](bool on){
   toggle->setText(on?"재생 목록  ▾":"재생 목록  ▸");listPanel->setVisible(on);
   if(on)reload();
  });
 }
 void resetCollection(){
  clearPrime();rundown->clear();lastLive.clear();
  busy=false;queue.clear();retry.clear();selected.clear();paths.clear();clearEditor();setEnabled(true);
  tree->clear();scenes->clear();endedAt.clear();status->hide();resetOptions();lock->setChecked(false);
  QSignalBlocker guard(autoBox);autoBox->setChecked(false);counts();
 }
 explicit Dialog():QWidget(nullptr){
  setObjectName("cueManager");
  setStyleSheet(R"(
   QWidget#cueManager {background:#1e2028;}
   #cueManager QTreeWidget {background:#20232b;alternate-background-color:#262934;border:1px solid #414753;}
   #cueManager QTreeWidget::item{padding:4px 1px;}
   #cueManager QTreeWidget::item:selected{background:#214366;}
   #cueManager QHeaderView::section {background:#303543;color:#eff4ff;padding:5px;}
   #cueManager QTabBar::tab{background:transparent;padding:6px 12px;}
   #cueManager QTabBar::tab:selected{color:#53deef;border-bottom:2px solid #39cfe4;}
   #cueManager QPushButton {padding:4px 7px;min-width:0px;}
   #cueManager QPushButton#section {text-align:left;background:#303543;border:1px solid #485063;font-weight:600;}
   #cueManager QPushButton#cueApply,#cueManager QPushButton#cueRemove{
    min-height:30px;border:1px solid transparent;border-radius:5px;font-weight:bold;color:white;}
   #cueManager QPushButton#cueApply{background:#205bc8;}
   #cueManager QPushButton#cueRemove{background:#b53342;}
   #cueManager QPushButton#cueApply:enabled:hover{background:#286de2;}
   #cueManager QPushButton#cueRemove:enabled:hover{background:#d2404e;}
   #cueManager QPushButton#cueApply:focus,#cueManager QPushButton#cueRemove:focus{border-color:white;}
   #cueManager QPushButton#cueApply:enabled:pressed{background:#163e88;}
   #cueManager QPushButton#cueRemove:enabled:pressed{background:#852131;}
   #cueManager QPushButton#cueApply:disabled{background:#283952;color:#a1afc7;}
   #cueManager QPushButton#cueRemove:disabled{background:#49313a;color:#c4a8b0;}
   #cueManager QLabel#cueSelected{color:#70def1;font-weight:bold;}
   #cueManager QPushButton#cueNativeApply:enabled{background:#384052;border:1px solid #66728a;color:white;}
   #cueManager QPushButton#cueNativeApply:enabled:hover{background:#505d74;}
   #cueManager QCheckBox::indicator:checked{background-color:#19768d;}
  )");
  auto *box=new QVBoxLayout(this);box->setContentsMargins(5,4,5,4);box->setSpacing(5);
  auto *top=new QHBoxLayout;box->addLayout(top);
  tabs->setExpanding(false);for(auto label:{"전체","적용됨","미적용"})tabs->addTab(label);
  top->addWidget(tabs,1);top->addWidget(lock);
  lock->setObjectName("cueLock");lock->setToolTip("수동 편집을 잠급니다. 송출 중인 소스는 항상 보호됩니다.");
  auto *bar=new QHBoxLayout;box->addLayout(bar);
  scope->addItems({"전체 장면","현재 프리뷰 장면","선택한 장면"});
  search->setObjectName("cueSearch");search->setPlaceholderText("미디어 소스 또는 장면 검색");search->setClearButtonEnabled(true);
  auto *refresh=new QPushButton("↻");refresh->setToolTip("새로고침");
  bar->addWidget(scope);bar->addWidget(search,1);bar->addWidget(refresh);
  scenes->setMaximumHeight(100);scenes->hide();box->addWidget(scenes);
  tree->setHeaderLabels({"미디어 소스","길이","상태","남은 시간","필터"});
  tree->setRootIsDecorated(false);tree->setMinimumHeight(136);tree->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Ignored);
  tree->setVerticalScrollMode(QAbstractItemView::ScrollPerItem);tree->setAlternatingRowColors(true);tree->setUniformRowHeights(true);
  tree->header()->setStretchLastSection(false);tree->header()->setSectionResizeMode(0,QHeaderView::Stretch);
  for(int i=1;i<=4;i++)tree->setColumnWidth(i,i==2?86:i==4?56:70);
  box->addWidget(tree,1);
  buildList(box);
  auto *tools=new QHBoxLayout;box->addLayout(tools);
  auto *all=new QPushButton("전체 선택"),*none=new QPushButton("선택 해제");
  all->setObjectName("cueAll");apply->setObjectName("cueApply");remove->setObjectName("cueRemove");autoBox->setObjectName("cueAuto");
  tools->addWidget(all);tools->addWidget(none);tools->addStretch();selectedCount->setObjectName("cueSelected");tools->addWidget(selectedCount);
  auto *actions=new QHBoxLayout;box->addLayout(actions);
  for(auto *button:{apply,remove}){
   button->setSizePolicy(QSizePolicy::Expanding,QSizePolicy::Minimum);
   actions->addWidget(button,1);
  }
  apply->setToolTip("체크한 미적용 소스에 SJ-Media Cue 필터를 추가합니다.");
  remove->setToolTip("체크한 소스의 필터와 저장된 In/Out 설정을 제거합니다.");
  box->addWidget(status);status->setWordWrap(true);status->hide();
  auto section=[&](QPushButton *button,QWidget *body,bool expanded=true){
   auto sectionName=button->text();button->setObjectName("section");button->setText((expanded?"⌄  ":"›  ")+sectionName);
   box->addWidget(button);box->addWidget(body);body->setVisible(expanded);
   connect(button,&QPushButton::clicked,this,[=]{body->setVisible(body->isHidden());button->setText((body->isHidden()?"›  ":"⌄  ")+sectionName);});
  };
  section(new QPushButton("구간 편집"),editArea);
  auto *editBox=new QVBoxLayout(editArea);editBox->setContentsMargins(0,0,0,0);editBox->setSpacing(2);
  auto *row=new QHBoxLayout;row->addWidget(target,1);row->addWidget(expand);editBox->addLayout(row);
  target->setTextFormat(Qt::PlainText);target->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
  expand->setEnabled(false);connect(expand,&QPushButton::clicked,this,[this]{openEditor(true);});
  section(new QPushButton("재생 옵션"),playback,false);
  auto *grid=new QGridLayout(playback);grid->setContentsMargins(3,2,3,2);
  const char *labels[]={"루프 반복","가능한 경우 하드웨어 디코딩 사용","재생이 끝나면 아무것도 표시하지 않기","선형 공간에 알파 값 적용하기"};
  for(int n=0;n<4;n++){checks[n]=new QCheckBox(labels[n]);checks[n]->setObjectName(keys[n]);grid->addWidget(checks[n],n/2,n%2);}
  auto *speedLine=new QHBoxLayout;speedLine->addWidget(new QLabel("속도"));
  auto *slider=new QSlider(Qt::Horizontal);
  slider->setRange(1,200);speed->setRange(1,200);speed->setSuffix("%");speed->setObjectName("speed_percent");
  connect(speed,&QSpinBox::valueChanged,slider,&QSlider::setValue);
  connect(slider,&QSlider::valueChanged,speed,&QSpinBox::setValue);
  speed->setValue(100);speedLine->addWidget(slider,1);speedLine->addWidget(speed);
  auto *normal=new QPushButton("↺");normal->setToolTip("속도 100%");speedLine->addWidget(normal);
  connect(normal,&QPushButton::clicked,this,[this]{speed->setValue(100);});grid->addLayout(speedLine,2,0,1,2);
  autoBox->setChecked(automatic);autoBox->setToolTip("현재 장면 모음에 저장합니다. 출력 중인 소스는 제외합니다.");
  auto *bottom=new QHBoxLayout;grid->addLayout(bottom,3,0,1,2);
  auto *reset=new QPushButton("초기화");reset->setObjectName("cueNativeReset");nativeApply->setObjectName("cueNativeApply");nativeApply->setToolTip("체크한 소스에 네 옵션과 속도를 함께 적용합니다. 체크하지 않은 옵션은 해제됩니다.");
  box->addWidget(autoBox);bottom->addStretch();bottom->addWidget(reset);bottom->addWidget(nativeApply);
  connect(reset,&QPushButton::clicked,this,[this]{resetOptions();});
  connect(nativeApply,&QPushButton::clicked,this,[this]{applyOptions();});
  connect(lock,&QCheckBox::toggled,this,[this](bool on){
   listPanel->setEnabled(!on);editArea->setEnabled(!on);playback->setEnabled(!on);autoBox->setEnabled(!on);counts();
  });
  connect(tree,&QTreeWidget::itemClicked,this,[this](QTreeWidgetItem *row,int column){
   Id id=row->data(0,Qt::UserRole).toByteArray();
   if(id.isEmpty()||row->isDisabled()||busy||lock->isChecked())return;
   if(column==4){
    selected={id};start(row->data(0,Qt::UserRole+1).toBool());reload();return;
   }
   if(id!=focusId||(!embedded&&!filterUuid.isEmpty())){clearEditor();focusId=id;openEditor(false);}
  });
  auto *foot=new QHBoxLayout;box->addLayout(foot);
  foot->addWidget(summary,1);foot->addWidget(new QLabel("<small>SunjooAn · v" FILTER_VERSION "</small>"));
  connect(autoBox,&QCheckBox::toggled,this,[](bool on){automatic=on;++generation;pending.clear();obs_frontend_save();});
  connect(scope,&QComboBox::currentIndexChanged,this,[this](int n){scenes->setVisible(n==2);reload();});
  connect(refresh,&QPushButton::clicked,this,[this]{reload();});
  connect(scenes,&QListWidget::itemChanged,this,[this]{QTimer::singleShot(0,this,[this]{reload();});});
  connect(search,&QLineEdit::textChanged,this,[this]{reload();});
  connect(tabs,&QTabBar::currentChanged,this,[this]{reload();});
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
 void showEvent(QShowEvent *e)override{QWidget::showEvent(e);QTimer::singleShot(0,this,[this]{if(isVisible())reload();});}
 void choose(bool on){
  QSignalBlocker block(tree);selected.clear();
  for(int i=0;i<tree->topLevelItemCount();++i){
   auto *item=tree->topLevelItem(i);if(item->isDisabled()||!item->data(0,Qt::UserRole).isValid())continue;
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
  int total=paths.size();
  selectedCount->setText(QString("%1개 선택").arg(add+del));
  summary->setText(QString("표시 %1    적용 %2    미적용 %3").arg(total).arg(found).arg(total-found));
  bool allow=!busy&&!lock->isChecked();
  apply->setEnabled(allow&&add);remove->setEnabled(allow&&del);nativeApply->setEnabled(allow&&(add+del));
 }
 std::future<cue_list::Files> fileCheck;
 cue_list::Files files;
 void reload(){
  if(busy||!ready)return;
  Scan scan;QSet<Id> roots;
  if(fileCheck.valid()&&fileCheck.wait_for(std::chrono::seconds(0))==std::future_status::ready)
   files=fileCheck.get();
  if(!fileCheck.valid()){
   QSet<QString> probePaths;
   for(const auto &row:scan.rows)if(!row.path.isEmpty()&&!cue_list::audioExtension(row.path))probePaths.insert(row.path);
   for(const auto &path:probePaths)if(!files.contains(path)){initialScan.start(60);break;}
   if(!probePaths.isEmpty())fileCheck=std::async(std::launch::async,[probePaths,previous=files]{
    return cue_list::inspect(probePaths,previous);
   });
  }
  for(int i=0;i<scenes->count();++i)if(scenes->item(i)->checkState()==Qt::Checked)roots.insert(scenes->item(i)->data(Qt::UserRole).toByteArray());
  QSignalBlocker guard(scenes),block(tree);
  int old=scenes->verticalScrollBar()->value();scenes->clear();
  for(auto i=scan.scenes.begin();i!=scan.scenes.end();++i){
   auto *item=new QListWidgetItem(i.value(),scenes);item->setData(Qt::UserRole,i.key());
   item->setCheckState(roots.contains(i.key())?Qt::Checked:Qt::Unchecked);
  }
  scenes->sortItems();scenes->doItemsLayout();scenes->verticalScrollBar()->setValue(old);
  if(scope->currentIndex()==1){
   roots.clear();
   auto *s=obs_frontend_preview_program_mode_active()?obs_frontend_get_current_preview_scene():obs_frontend_get_current_scene();
   if(s)roots.insert(obs_source_get_uuid(s));obs_source_release(s);
  }
  const cue_list::ListPosition position(tree);tree->clear();QSet<Id> keep;
  const auto query=search->text().trimmed();
  QMap<Id,QString> nextPaths;
  QMap<QString,QList<Id>> groups;
  for(auto i=scan.rows.begin();i!=scan.rows.end();++i)groups[i->scenes.join(", ")].append(i.key());
  bool editing=false;int color=0;
  for(auto group=groups.begin();group!=groups.end();++group){
   bool header=false;
   auto members=group.value();
   std::sort(members.begin(),members.end(),[&](const Id &a,const Id &b){
    return QString::localeAwareCompare(scan.rows.value(a).name,scan.rows.value(b).name)<0;
   });
   for(const auto &key:members){
   auto i=scan.rows.find(key);
   if(!i->path.isEmpty()&&(cue_list::audioExtension(i->path)||!files.contains(i->path)||files.value(i->path).audio))continue;
   if(scope->currentIndex()&&!i->roots.intersects(roots))continue;
   if((tabs->currentIndex()==2&&i->applied)||(tabs->currentIndex()==1&&!i->applied))continue;
   QString names=i->scenes.join(", ");
   if(!query.isEmpty()&&!names.contains(query,Qt::CaseInsensitive)&&!i->name.contains(query,Qt::CaseInsensitive))continue;
   if(!header){
    auto *head=new QTreeWidgetItem(tree,{QString("  %1").arg(names)});head->setFirstColumnSpanned(true);
    head->setFlags(Qt::ItemIsEnabled);head->setBackground(0,QColor(color%2?"#38324f":"#183d4a"));
    head->setForeground(0,QColor(color%2?"#cebaff":"#58deed"));++color;header=true;
   }
   QString state=i->valid?"대기":"로컬 파일 없음";
   if(files.contains(i->path)&&files.value(i->path).size<0)state+=" · 파일 접근 불가";
   else if(i->error)state+=" · 파일/디코더 오류";
   if(i->live)state="● 송출 중 🔒";
   auto seconds=(files.value(i->path).duration+500)/1000;
   auto length=seconds?QString("%1:%2").arg(seconds/60,2,10,QChar('0')).arg(seconds%60,2,10,QChar('0')):QString("–");
   auto *item=new QTreeWidgetItem(tree,{i->name,length,state,"",i->applied?"✓ ON":"OFF"});
   item->setBackground(4,QColor(i->applied?"#00845f":"#343947"));item->setTextAlignment(4,Qt::AlignCenter);
   item->setToolTip(0,names);item->setToolTip(2,state);item->setToolTip(4,i->applied?"필터 제거":"필터 적용");
   if(i->live)item->setForeground(2,QColor("#ff6060"));
   nextPaths.insert(i.key(),i->path);
   item->setToolTip(1,names);item->setData(0,Qt::UserRole,i.key());item->setData(0,Qt::UserRole+1,i->applied);
   bool locked=i->live||(!i->valid&&!i->applied);
   if(!locked&&selected.contains(i.key())&&paths.value(i.key())==i->path)keep.insert(i.key());
   if(!locked&&focusId==i.key()&&focusPath==i->path){
    editing=true;tree->setCurrentItem(item);
    if(i->applied!=!filterUuid.isEmpty()){clearEditor();focusId=i.key();openEditor(false);}
   }
   item->setCheckState(0,keep.contains(i.key())?Qt::Checked:Qt::Unchecked);item->setDisabled(locked);
  }
  }
  if(!editing&&!focusId.isEmpty())clearEditor();
  updateList(scan);
  paths=nextPaths;selected=keep;refreshTime();counts();position.restore(tree);
 }
 void start(bool del){
  if(busy||lock->isChecked()||selected.isEmpty())return;
  const auto ids=selected.values();
  const auto epoch=generation.load();QPointer<Dialog> guard(this);
  if(del&&QMessageBox::question(this,"SJ-Media Cue 제거","선택한 소스의 SJ-Media Cue과 저장된 In/Out 설정을 제거합니다. 공유 장면에도 반영됩니다. 계속할까요?",QMessageBox::Yes|QMessageBox::No,QMessageBox::No)!=QMessageBox::Yes)return;
  if(!guard||!ready||epoch!=generation.load())return;
  retry.clear();errors.clear();status->setToolTip({});
  queue=ids;busy=true;removing=del;done=skipped=failed=0;
  setEnabled(false);counts();step();
 }
 void step(){
  if(!busy||!ready)return;status->show();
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
  status->setText(QString("%1 %2 · 성공 %3 · 제외 %4 · 실패 %5")
   .arg(removing?"필터 제거":"필터 적용").arg(failed?"결과 확인":"완료").arg(done).arg(skipped).arg(failed));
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
 std::lock_guard<std::mutex> guard(listMutex);
 if(saving){
  obs_data_set_bool(d,setting,automatic.load());
  obs_data_set_string(d,listKey,savedList.constData());
 }else{
  automatic=obs_data_get_bool(d,setting);
  savedList=obs_data_get_string(d,listKey);
 }
}
void event(obs_frontend_event e,void*){
 if(e==OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING||e==OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP||e==OBS_FRONTEND_EVENT_EXIT){
  ready=false;++generation;pending.clear();requested.clear();if(window)window->resetCollection();
  if(e==OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP)automatic=false;
 }
 if(e==OBS_FRONTEND_EVENT_FINISHED_LOADING||e==OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED){
  ready=true;
  if(window){window->restoreList();QSignalBlocker block(window->autoBox);window->autoBox->setChecked(automatic.load());window->reload();}
 }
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
 scroller=new QScrollArea;scroller->setWidgetResizable(true);scroller->setFrameShape(QFrame::NoFrame);
 window=new Dialog;scroller->setWidget(window);
 if(!obs_frontend_add_dock_by_id(dockId,title,scroller.data())){
  delete scroller.data();blog(LOG_ERROR,"[SJ-Media Cue] dock registration failed");
 }
}
void cue_manager_unload(){
 if(!dispatcher)return;
 ready=false;hooks(false);obs_frontend_remove_save_callback(save,nullptr);obs_frontend_remove_event_callback(event,nullptr);
 if(scroller){obs_frontend_remove_dock(dockId);delete scroller.data();}
 delete dispatcher;dispatcher=nullptr;
}
