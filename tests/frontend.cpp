#include <obs-module.h>
#include <obs-frontend-api.h>
#include <QApplication>
#include <QPointer>
#include <QAbstractItemView>
#include <memory>
#include <QDialog>
#include <QDockWidget>
#include <QSpinBox>
#include <QTimer>
#include <QWidget>
#include <QPixmap>
#include <QImage>
#include <graphics/vec4.h>
#include <util/platform.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <QPushButton>
#include <QLabel>
#include <QDoubleSpinBox>
#include <QMouseEvent>
#include <QScrollBar>
#include <QCheckBox>
OBS_DECLARE_MODULE()
static int failures=0;
static bool hostBaseline=false;
static bool rangeMode=false;
static bool previewAudioMode=false;
static bool editorMode=false;
static bool standbyMode=false,standbyIn=false;
static bool replayMode=false,replayEof=false,replayIn=false,resetMode=false;
static std::atomic<int> previewNoise{0},programSound{0};
static std::atomic<bool> watchPreview{true};
static void captureAudio(void*,obs_source_t*,const audio_data *d,bool){for(size_t ch=0;ch<audio_output_get_channels(obs_get_audio());++ch)if(d->data[ch]){auto *f=reinterpret_cast<float*>(d->data[ch]);for(uint32_t i=0;i<d->frames;++i)if(f[i]!=0.0f||!std::isfinite(f[i])){if(watchPreview)++previewNoise;else ++programSound;}}}
// The native clock includes prefetched frames; require actual cue completion too.
static bool previewReady(obs_source_t *clip,int64_t target=0){
 auto *filter=obs_source_get_filter_by_name(clip,"Cue Control");if(!filter)return false;
 auto *p=obs_source_properties(filter);std::string status=obs_property_description(obs_properties_get(p,"status"));obs_properties_destroy(p);obs_source_release(filter);
 auto state=obs_source_media_get_state(clip);auto time=obs_source_media_get_time(clip);
 const bool holding=state==OBS_MEDIA_STATE_PAUSED||(!target&&state==OBS_MEDIA_STATE_STOPPED&&obs_source_get_width(clip));
 bool ready=status.find("프리뷰 대기")!=std::string::npos&&holding&&std::abs(time-target)<(target?80:150);if(!ready)blog(LOG_INFO,"[FILTER-UI] Cue observation state=%d time=%lld target=%lld status=%s",state,(long long)time,(long long)target,status.c_str());return ready;
}
static uint64_t firstHash=0;
static uint64_t clipHash(obs_source_t *source){
 uint64_t hash=1469598103934665603ull;
 obs_enter_graphics();auto *rt=gs_texrender_create(GS_RGBA,GS_ZS_NONE);auto *stage=gs_stagesurface_create(320,180,GS_RGBA);
 if(gs_texrender_begin(rt,320,180)){vec4 clear={};gs_clear(GS_CLEAR_COLOR,&clear,0,0);gs_ortho(0,320,0,180,-100,100);obs_source_video_render(source);gs_texrender_end(rt);gs_stage_texture(stage,gs_texrender_get_texture(rt));uint8_t *p=nullptr;uint32_t stride=0;if(gs_stagesurface_map(stage,&p,&stride)){for(int y=0;y<180;++y)for(int x=0;x<320*4;++x){hash^=p[y*stride+x];hash*=1099511628211ull;}gs_stagesurface_unmap(stage);}}
 gs_stagesurface_destroy(stage);gs_texrender_destroy(rt);obs_leave_graphics();return hash;
}
static void check(bool ok,const char *s){if(hostBaseline){blog(LOG_INFO,"[CUE-HOST-BASELINE] observed=%d: %s",ok,s);return;}blog(ok?LOG_INFO:LOG_ERROR,"[FILTER-UI] %s: %s",ok?"PASS":"FAIL",s);failures+=!ok;}
static bool programImage(){
 auto *root=obs_get_output_source(0);if(!root)return false;
 obs_video_info vi={};obs_get_video_info(&vi);obs_enter_graphics();auto *rt=gs_texrender_create(GS_RGBA,GS_ZS_NONE);auto *stage=gs_stagesurface_create(640,360,GS_RGBA);bool ok=false;
 if(gs_texrender_begin(rt,640,360)){
  vec4 clear={};gs_clear(GS_CLEAR_COLOR,&clear,0,0);gs_ortho(0,float(vi.base_width),0,float(vi.base_height),-100,100);obs_source_video_render(root);gs_texrender_end(rt);gs_stage_texture(stage,gs_texrender_get_texture(rt));uint8_t *p=nullptr;uint32_t stride=0;
  if(gs_stagesurface_map(stage,&p,&stride)){int colored=0;for(int y=0;y<360;++y)for(int x=0;x<640;++x)colored+=p[y*stride+x*4]+p[y*stride+x*4+1]+p[y*stride+x*4+2]>50;QImage image(p,640,360,stride,QImage::Format_RGBA8888);ok=colored>500&&image.save(TEST_IMAGE);blog(LOG_INFO,"[FILTER-UI] Program GPU colored pixels=%d",colored);gs_stagesurface_unmap(stage);}
 }
 gs_stagesurface_destroy(stage);gs_texrender_destroy(rt);obs_leave_graphics();obs_source_release(root);return ok;
}
static void finish(obs_source_t *clip,obs_scene_t *blank,obs_scene_t *media){
 if(clip&&(previewAudioMode||editorMode||standbyMode||replayMode||resetMode))obs_source_remove_audio_capture_callback(clip,captureAudio,nullptr);
 if(blank)obs_frontend_set_current_preview_scene(obs_scene_get_source(blank));
 if(clip)obs_source_remove(clip);
 if(media)obs_canvas_scene_remove(media);
 obs_source_release(clip);obs_scene_release(blank);obs_scene_release(media);
 blog(LOG_INFO,"[FILTER-UI] COMPLETE failures=%d",failures);
 QTimer::singleShot(1500,[]{for(auto *w:QApplication::topLevelWidgets())if(qobject_cast<QDialog*>(w))w->close();static_cast<QWidget*>(obs_frontend_get_main_window())->close();QCoreApplication::quit();});
}
struct FirstCueSample {
 obs_source_t *clip=nullptr;
 uint64_t selectedAt=0,shownAt=0,shownHash=0;
 uint64_t base=0,peak=0,readyAt=0;
 os_cpu_usage_info_t *cpu=nullptr;
 unsigned changed=0;
 std::atomic<bool> seen{false};
 bool sampleRendered=false;
 std::atomic<unsigned> renderedPictures{0},renderedChanges{0};
 std::atomic<unsigned> standbyMissing{0};
 std::atomic<uint64_t> transitionAt{0};
 std::atomic<unsigned> outputFrames{0},darkFrames{0},backgroundLuma{0};
 std::atomic<unsigned> cueRenders{0},missingCueRenders{0};
};
static void firstCueRendered(void *data){
 auto *sample=static_cast<FirstCueSample*>(data);
 const auto start=sample->transitionAt.load(),pts=obs_get_video_frame_time();
 if(!start||pts<start){
  if(!start&&sample->seen){
   if(!obs_source_get_width(sample->clip))++sample->standbyMissing;
   if(sample->sampleRendered){
    const auto picture=clipHash(sample->clip);
    ++sample->renderedPictures;
    if(picture!=sample->shownHash)++sample->renderedChanges;
   }
  }
  return;
 }
 ++sample->cueRenders;
 if(!obs_source_get_width(sample->clip))++sample->missingCueRenders;
}
static void addFadeBackground(obs_scene_t *scene){
 obs_video_info vi={};obs_get_video_info(&vi);
 auto *settings=obs_data_create();
 obs_data_set_int(settings,"width",vi.base_width);obs_data_set_int(settings,"height",vi.base_height);
 obs_data_set_int(settings,"color",0xffffffff);
 auto *source=obs_source_create_private("color_source_v3","First cue test background",settings);
 obs_data_release(settings);
 obs_scene_add(scene,source);obs_source_release(source);
}
static void firstCueOutput(void *data,video_data *frame){
 auto *sample=static_cast<FirstCueSample*>(data);
 const auto start=sample->transitionAt.load();
 unsigned luma=0;
 for(unsigned y=0;y<36;++y)for(unsigned x=0;x<64;++x)
  luma+=frame->data[0][y*frame->linesize[0]+x];
 if(!start||frame->timestamp<start){sample->backgroundLuma=luma/(64*36);return;}
 ++sample->outputFrames;
 if(luma<20*64*36){
  ++sample->darkFrames;
  blog(LOG_INFO,"[FIRST-CUE] dark_ms=%.2f",double(frame->timestamp-start)/1e6);
 }
}
static void firstCueTest(obs_source_t *clip,obs_scene_t *blank,obs_scene_t *media,obs_sceneitem_t *item,uint64_t reference=0){
 const bool script=qEnvironmentVariableIsSet("FILTER_TEST_READYTOCUE");
 const bool cut=qEnvironmentVariableIsSet("FILTER_TEST_LOOP_CUT");
 const bool early=qEnvironmentVariableIsSet("FILTER_TEST_FIRST_CUE_EARLY");
 const bool bench=qEnvironmentVariableIsSet("FILTER_TEST_CUE_BENCH");
 auto sample=std::make_shared<FirstCueSample>();
 sample->sampleRendered=qEnvironmentVariableIsSet("FILTER_TEST_RENDER_CHECK");
 sample->clip=clip;
 obs_video_info vi={};obs_get_video_info(&vi);
 vec2 bounds={float(vi.base_width),float(vi.base_height)};
 obs_sceneitem_set_bounds_type(item,OBS_BOUNDS_STRETCH);obs_sceneitem_set_bounds(item,&bounds);
 if(!script)obs_source_add_audio_capture_callback(clip,captureAudio,nullptr);
 const auto emptyHash=clipHash(clip);
 video_scale_info format={};format.format=VIDEO_FORMAT_NV12;format.width=64;format.height=36;
 obs_add_raw_video_callback(&format,firstCueOutput,sample.get());
 obs_add_main_rendered_callback(firstCueRendered,sample.get());
 auto *timer=new QTimer(qApp);
 QObject::connect(timer,&QTimer::timeout,[=]{
  const auto now=os_gettime_ns();
  const auto hash=clipHash(clip);
  if(!sample->shownAt&&hash!=emptyHash){sample->shownAt=now;sample->shownHash=hash;sample->seen=true;}
  if(sample->shownAt&&sample->shownHash!=hash){
   if(++sample->changed<=3)blog(LOG_INFO,"[CUE-CHECK] poll_ms=%.2f empty=%d width=%u state=%d",
     double(now-sample->selectedAt)/1e6,hash==emptyHash,obs_source_get_width(clip),int(obs_source_media_get_state(clip)));
  }
  const auto state=obs_source_media_get_state(clip);
  const bool ready=script?state==OBS_MEDIA_STATE_PAUSED&&hash!=emptyHash:
                         state==OBS_MEDIA_STATE_STOPPED&&obs_source_get_width(clip)&&previewReady(clip);
  if(ready&&!sample->readyAt)sample->readyAt=now;
  if(bench){
   sample->peak=std::max(sample->peak,os_get_proc_resident_size());
   if(now-sample->selectedAt<1200000000ull)return;
   blog(LOG_INFO,"[AB] prep_cpu=%.3f peak_delta=%.2f changed=%u at1200_ready=%d",os_cpu_usage_info_query(sample->cpu),
        (double(sample->peak)-sample->base)/1048576,sample->changed,ready);
  }else if(!ready&&!(early&&sample->shownAt)&&now-sample->selectedAt<1800000000ull)return;
  timer->stop();timer->deleteLater();
  blog(LOG_INFO,"[FIRST-CUE] shown_ms=%.2f ready_ms=%.2f first=%llu settled=%llu noise=%d",
       sample->shownAt?double(sample->shownAt-sample->selectedAt)/1e6:-1.0,sample->readyAt?double(sample->readyAt-sample->selectedAt)/1e6:-1.0,
       (unsigned long long)sample->shownHash,(unsigned long long)hash,previewNoise.load());
  if(reference)check(sample->shownHash==reference&&hash==reference,"Return matches original still");
  if(early)check(!ready&&sample->shownAt,"Transition requested after the first picture and before Stop settles");
  else check(ready&&sample->shownAt&&sample->shownHash==hash,"First visible preview picture matches the settled frame-zero cue");
  if(!script)check(previewNoise==0,"Cold frame-zero preparation stays silent");
  const int holdMs=std::clamp(qEnvironmentVariableIntValue("FILTER_TEST_IDLE_MS"),2000,60000);
  QTimer::singleShot(bench?holdMs:early?0:100,[=]{
   if(bench){
    const auto cpu=os_cpu_usage_info_query(sample->cpu);
    os_cpu_usage_info_destroy(sample->cpu);
    const auto resident=os_get_proc_resident_size();
    const bool same=clipHash(clip)==sample->shownHash;
    blog(LOG_INFO,"[AB] idle_cpu=%.3f resident_mib=%.2f idle_delta=%.2f same_at_end=%d noise=%d no_width=%u",
         cpu,double(resident)/1048576,(double(resident)-sample->base)/1048576,same,previewNoise.load(),sample->standbyMissing.load());
    check(same&&!sample->changed&&!sample->standbyMissing&&previewNoise==0,"Standby picture remains present, unchanged and silent");
    if(sample->sampleRendered){
     blog(LOG_INFO,"[CUE-CHECK] rendered=%u changed=%u",sample->renderedPictures.load(),sample->renderedChanges.load());
     check(sample->renderedPictures>=30&&!sample->renderedChanges,"Every rendered standby picture matches the initial image");
    }
   }
   watchPreview=false;
   const auto background=sample->backgroundLuma.load();
   auto *output=obs_get_output_source(0);
   const float progress=output?obs_transition_get_time(output):-1.0f;
   obs_source_release(output);
   blog(LOG_INFO,"[FADE-PROBE] prior transition progress=%.4f",progress);
   check(progress==0.0f||progress>=1.0f,"Studio Mode accepts a new transition");
   blog(LOG_INFO,"[FADE-PROBE] last outgoing luma=%u",background);
   check(background>220,"Outgoing program has the white reference background");
   sample->transitionAt=os_gettime_ns();
   obs_frontend_preview_program_trigger_transition();
   const auto transitionMs=obs_frontend_get_transition_duration();
   QTimer::singleShot(cut?500:transitionMs+300,[=]{
    obs_remove_raw_video_callback(firstCueOutput,sample.get());
    obs_remove_main_rendered_callback(firstCueRendered,sample.get());
    const auto frames=sample->outputFrames.load(),dark=sample->darkFrames.load();
    blog(LOG_INFO,"[FIRST-CUE] transition=%s frames=%u black=%u",cut?"cut":"fade",frames,dark);
    const auto cueRenders=sample->cueRenders.load(),missing=sample->missingCueRenders.load();
    blog(LOG_INFO,"[FADE-PROBE] cue render samples=%u missing=%u",cueRenders,missing);
    check(cueRenders>0&&missing==0,"Incoming cue retains a renderable frame through decoder handoff");
    check(frames>4&&dark==0,"Actual transition output contains no black frames");
    check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PLAYING&&clipHash(clip)!=hash,
          "Program plays video after the frame-zero cue");
    if(!script){check(programSound>0,"Program audio starts after the frame-zero cue");obs_source_remove_audio_capture_callback(clip,captureAudio,nullptr);}
    obs_frontend_set_current_preview_scene(obs_scene_get_source(blank));
    obs_frontend_preview_program_trigger_transition();
    QTimer::singleShot(cut?700:transitionMs+100,[=]{finish(clip,blank,media);});
   });
  });
 });
 // Sample the outgoing program before selecting a fast cached preview.
 QTimer::singleShot(early?200:0,[=]{
 timer->setTimerType(Qt::PreciseTimer);
 timer->start(10);
 if(bench){sample->base=sample->peak=os_get_proc_resident_size();sample->cpu=os_cpu_usage_info_start();}
 sample->selectedAt=os_gettime_ns();
 obs_frontend_set_current_preview_scene(obs_scene_get_source(media));
 });
}
static void previewAudioVisit(obs_source_t *clip,obs_scene_t *blank,obs_scene_t *media,int remaining){
 obs_frontend_set_current_preview_scene(obs_scene_get_source(blank));
 QTimer::singleShot(150,[clip,blank,media,remaining]{obs_frontend_set_current_preview_scene(obs_scene_get_source(media));
  QTimer::singleShot(400,[clip,blank,media,remaining]{
   if(remaining>1){previewAudioVisit(clip,blank,media,remaining-1);return;}
   check(previewNoise==0,"Real 10 preview-away / return cycles contain ZERO nonzero samples on all channels");
   check(previewReady(clip),"Real repeated preview return holds first frame paused");
   check(clipHash(clip)==firstHash,"Real repeated preview return keeps the original first GPU picture");
   watchPreview=false;obs_frontend_preview_program_trigger_transition();
   QTimer::singleShot(1000,[clip,blank,media]{blog(LOG_INFO,"[FILTER-UI] audio samples program=%d preview=%d active=%d state=%d time=%lld",programSound.load(),previewNoise.load(),obs_source_active(clip),obs_source_media_get_state(clip),(long long)obs_source_media_get_time(clip));check(programSound>1000,"Audio gate still passes actual program audio after preview cycles");
    obs_frontend_set_current_preview_scene(obs_scene_get_source(blank));obs_frontend_preview_program_trigger_transition();
    QTimer::singleShot(900,[clip,blank,media]{check(!obs_source_active(clip),"Real audio regression test has fully left program before checking preview silence");obs_frontend_set_current_preview_scene(obs_scene_get_source(media));watchPreview=true;
     QTimer::singleShot(500,[clip,blank,media]{check(previewNoise==0,"Real preview return after program playback is also exactly silent");finish(clip,blank,media);});
    });
   });
  });
 });
}
static QDialog *editorDialog(){for(auto *w:QApplication::topLevelWidgets())if(w->objectName()=="sunjoo_cue_editor")return qobject_cast<QDialog*>(w);return nullptr;}
static void openEditor(obs_source_t *clip){auto *filter=obs_source_get_filter_by_name(clip,"Cue Control");auto *p=obs_source_properties(filter);check(p&&obs_properties_get(p,"edit_range"),"Timeline editor button available in filter properties");if(p&&obs_properties_get(p,"edit_range"))obs_property_button_clicked(obs_properties_get(p,"edit_range"),filter);obs_properties_destroy(p);obs_source_release(filter);}
static void dragTimeline(QWidget *timeline,double from,double to){
 if(!timeline)return;auto point=[&](double ratio){return QPointF(24+ratio*(timeline->width()-48),44);};
 for(auto type:{QEvent::MouseButtonPress,QEvent::MouseMove,QEvent::MouseButtonRelease}){auto pos=point(type==QEvent::MouseButtonPress?from:to);QMouseEvent e(type,pos,QPointF(timeline->mapToGlobal(pos.toPoint())),type==QEvent::MouseMove?Qt::NoButton:Qt::LeftButton,type==QEvent::MouseButtonRelease?Qt::NoButton:Qt::LeftButton,Qt::NoModifier);QApplication::sendEvent(timeline,&e);}
}
static void editorTest(obs_source_t *clip,obs_scene_t *blank,obs_scene_t *media){
 obs_frontend_preview_program_trigger_transition();
 QTimer::singleShot(850,[clip,blank,media]{openEditor(clip);
  QTimer::singleShot(700,[clip,blank,media]{auto *dialog=editorDialog();check(dialog&&dialog->property("editor_ready").toBool(),"Independent timeline editor loads actual video");if(!dialog){finish(clip,blank,media);return;}
   check(dialog->findChild<QLabel*>("cue_editor_signature")!=nullptr,"Editor displays SunjooAn and version signature");
   auto *timeline=dialog->findChild<QWidget*>("cue_timeline");auto *canvas=dialog->findChild<QWidget*>("cue_video_preview");check(timeline&&canvas&&canvas->property("frame_count").toInt()>0,"Editor decodes and displays its own video frame");
   check(!dialog->findChild<QCheckBox*>("cue_show_thumbnails")->isChecked()&&!dialog->findChild<QCheckBox*>("cue_show_waveform")->isChecked(),"Both visual options are OFF by default");
   check(timeline->height()==84&&timeline->property("thumbnail_count").toInt()==0&&timeline->property("waveform_bins").toInt()==0,"Default timeline has only editing bar and generates no optional data");
   dialog->findChild<QCheckBox*>("cue_show_thumbnails")->setChecked(true);dialog->findChild<QCheckBox*>("cue_show_waveform")->setChecked(true);
   auto before=obs_source_media_get_time(clip);auto originalPicture=clipHash(clip);auto audioBefore=programSound.load();dragTimeline(timeline,0,0.25);dragTimeline(timeline,1,0.75);dragTimeline(timeline,0.5,0.5);
   QTimer::singleShot(600,[clip,blank,media,dialog,timeline,canvas,before,originalPicture,audioBefore]{
    auto duration=timeline->property("duration_ms").toLongLong();check(std::abs(dialog->property("in_ms").toLongLong()-duration/4)<50&&std::abs(dialog->property("out_ms").toLongLong()-duration*3/4)<50,"Mouse dragging independently selects In and Out handles");
    check(std::abs(canvas->property("frame_ms").toLongLong()-duration/2)<70,"Dragging timeline shows decoded frame near selected position, not only keyframe");
    check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PLAYING&&obs_source_media_get_time(clip)>before+350&&clipHash(clip)!=originalPicture,"Scrubbing editor cannot pause, rewind or freeze live program");
    check(programSound>audioBefore+1000,"Live program audio continues while the separate editor scrubs");
    check(timeline->property("thumbnail_count").toInt()>0,"Actual decoded video thumbnails appear on timeline");
    check(timeline->property("waveform_bins").toInt()>0&&timeline->height()==216,"Opt-in displays independently decoded audio waveform and thumbnails");
    dialog->grab().save(TEST_EDITOR_IMAGE);
    dialog->findChild<QPushButton*>("cue_zoom_in")->click();
    check(timeline->property("view_end_ms").toLongLong()-timeline->property("view_start_ms").toLongLong()<duration,"Zoom in reduces visible timeline interval");
    dialog->findChild<QScrollBar*>("cue_timeline_pan")->setValue(1000000);
    check(timeline->property("view_start_ms").toLongLong()>0,"Scrollbar pans the enlarged timeline");
    dialog->findChild<QPushButton*>("cue_zoom_out")->click();
    check(timeline->property("view_end_ms").toLongLong()-timeline->property("view_start_ms").toLongLong()==duration,"Zoom out restores full visible interval");
    dragTimeline(timeline,0.25,0.25);dialog->findChild<QPushButton*>("cue_zoom_in")->click();dialog->findChild<QPushButton*>("cue_zoom_in")->click();
    auto previousIn=dialog->property("in_ms").toLongLong();auto viewStart=timeline->property("view_start_ms").toLongLong(),viewEnd=timeline->property("view_end_ms").toLongLong();auto fraction=double(previousIn-viewStart)/(viewEnd-viewStart);dragTimeline(timeline,fraction,fraction+0.01);
    check(dialog->property("in_ms").toLongLong()>previousIn&&dialog->property("in_ms").toLongLong()-previousIn<50,"Zoomed handle drag makes fine sub-50ms In adjustment");
    dialog->findChild<QDoubleSpinBox*>("cue_in_seconds")->setValue(previousIn/1000.0);dialog->findChild<QPushButton*>("cue_zoom_reset")->click();
    check(timeline->property("view_start_ms").toLongLong()==0&&timeline->property("view_end_ms").toLongLong()==duration,"Full-view button resets zoom and panning");
    dialog->findChild<QCheckBox*>("cue_show_thumbnails")->setChecked(false);check(timeline->height()==150&&timeline->property("waveform_visible").toBool(),"Thumbnails can be hidden independently while retaining waveform");
    dialog->findChild<QCheckBox*>("cue_show_waveform")->setChecked(false);check(timeline->height()==84&&timeline->property("waveform_bins").toInt()==0&&timeline->property("thumbnail_count").toInt()==0,"Hiding both clears optional caches and collapses rows");
    for(int i=0;i<20;++i){dialog->findChild<QCheckBox*>("cue_show_waveform")->setChecked(true);dialog->findChild<QCheckBox*>("cue_show_waveform")->setChecked(false);}check(timeline->property("waveform_bins").toInt()==0,"Rapid waveform toggles discard cancelled work");
    auto *filter=obs_source_get_filter_by_name(clip,"Cue Control");auto *s=obs_source_get_settings(filter);check(obs_data_get_double(s,"in_seconds")==0&&obs_data_get_double(s,"out_seconds")==0,"Dragging edits only dialog draft before Apply");obs_data_release(s);obs_source_release(filter);
    dialog->findChild<QPushButton*>("cue_cancel")->click();
    QTimer::singleShot(120,[clip,blank,media]{check(editorDialog()==nullptr,"Cancel closes editor and releases decoder");openEditor(clip);
     QTimer::singleShot(500,[clip,blank,media]{auto *dialog=editorDialog();if(!dialog){check(false,"Editor reopened");finish(clip,blank,media);return;}auto *timeline=dialog->findChild<QWidget*>("cue_timeline");
      check(dialog->property("in_ms").toLongLong()==0,"Cancel did not save draft range");dragTimeline(timeline,0,0.125);dragTimeline(timeline,1,0.5);dragTimeline(timeline,0.25,0.25);
      QTimer::singleShot(400,[clip,blank,media,dialog]{dialog->grab().save(QString(TEST_EDITOR_IMAGE).replace(".png","-default.png"));auto *canvas=dialog->findChild<QWidget*>("cue_video_preview");auto frame=canvas->property("frame_ms").toLongLong();dialog->findChild<QPushButton*>("cue_next")->click();
       QTimer::singleShot(200,[clip,blank,media,dialog,canvas,frame]{check(canvas->property("frame_ms").toLongLong()>frame,"One-frame step changes editor preview independently");dialog->findChild<QPushButton*>("cue_previous")->click();
        QTimer::singleShot(200,[clip,blank,media,dialog,canvas,frame]{check(canvas->property("frame_ms").toLongLong()==frame,"Previous-frame button returns to the exact earlier displayed frame");dialog->findChild<QPushButton*>("cue_next")->click();
        QTimer::singleShot(200,[clip,blank,media,dialog,canvas,frame]{check(canvas->property("frame_ms").toLongLong()>frame,"Next-frame button works again after stepping backward");dialog->findChild<QPushButton*>("cue_play")->click();
        QTimer::singleShot(250,[clip,blank,media,dialog,canvas,frame]{dialog->findChild<QPushButton*>("cue_play")->click();check(canvas->property("frame_ms").toLongLong()>frame+80,"Editor has independent preview playback");auto beforeApply=obs_source_media_get_time(clip);auto chosenIn=dialog->property("in_ms").toLongLong(),chosenOut=dialog->property("out_ms").toLongLong();dialog->findChild<QPushButton*>("cue_apply")->click();
         QTimer::singleShot(250,[clip,blank,media,beforeApply,chosenIn,chosenOut]{auto *f=obs_source_get_filter_by_name(clip,"Cue Control");auto *s=obs_source_get_settings(f);check(std::abs(obs_data_get_double(s,"in_seconds")*1000-chosenIn)<2&&std::abs(obs_data_get_double(s,"out_seconds")*1000-chosenOut)<2,"Apply persists dragged In/Out values to existing filter");obs_data_release(s);obs_source_release(f);
          check(obs_source_media_get_time(clip)>beforeApply+120&&obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PLAYING,"Applying range preserves current live program playback");
          auto *parentSettings=obs_source_get_settings(clip);check(obs_data_get_bool(parentSettings,"looping"),"Applying draft does not change live program loop settings");obs_data_release(parentSettings);
          obs_frontend_source_list transitions={};obs_frontend_get_transitions(&transitions);for(size_t i=0;i<transitions.sources.num;++i)if(!strcmp(obs_source_get_id(transitions.sources.array[i]),"cut_transition"))obs_frontend_set_current_transition(transitions.sources.array[i]);obs_frontend_source_list_free(&transitions);
          obs_frontend_set_current_preview_scene(obs_scene_get_source(blank));obs_frontend_preview_program_trigger_transition();
          QTimer::singleShot(3500,[clip,blank,media,chosenIn]{blog(LOG_INFO,"[FILTER-UI] edited In expected=%lld actual=%lld state=%d",(long long)chosenIn,(long long)obs_source_media_get_time(clip),obs_source_media_get_state(clip));check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PAUSED&&std::abs(obs_source_media_get_time(clip)-chosenIn)<100,"Next preview cue uses the visually edited In point");openEditor(clip);QTimer::singleShot(500,[clip,blank,media]{auto *dialog=editorDialog();if(!dialog){check(false,"Lifecycle editor opens");finish(clip,blank,media);return;}dialog->findChild<QCheckBox*>("cue_show_waveform")->setChecked(true);auto *filter=obs_source_get_filter_by_name(clip,"Cue Control");obs_source_filter_remove(clip,filter);obs_source_release(filter);dialog->findChild<QPushButton*>("cue_apply")->click();check(!dialog->property("editor_error").toString().isEmpty(),"Applying after original filter removal is safely rejected");dialog->findChild<QPushButton*>("cue_cancel")->click();QTimer::singleShot(150,[clip,blank,media]{check(editorDialog()==nullptr,"Closing during waveform analysis cancels and joins workers");finish(clip,blank,media);});});});
         });
        });
       });});});
      });
     });
    });
   });
  });
 });
}
static void standbyTest(obs_source_t *clip,obs_scene_t *blank,obs_scene_t *media){
 const int64_t target=standbyIn?500:0;firstHash=clipHash(clip);watchPreview=false;obs_frontend_preview_program_trigger_transition();
 QTimer::singleShot(850,[clip,blank,media,target]{
  check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PLAYING&&obs_source_media_get_time(clip)>target+100,"Real preview-to-program transition still auto plays");obs_source_media_stop(clip);
  QTimer::singleShot(1000,[clip,blank,media,target]{
   blog(LOG_INFO,"[FILTER-UI] Standby state=%d time=%lld target=%lld",obs_source_media_get_state(clip),(long long)obs_source_media_get_time(clip),(long long)target);
    check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PAUSED&&std::abs(obs_source_media_get_time(clip)-target)<(target?80:150),"Real program waits on paused first/In frame");check(clipHash(clip)==firstHash,"Real program holds original cue GPU picture");check(programImage(),"Actual program output retains non-black cue picture");auto *f=obs_source_get_filter_by_name(clip,"Cue Control");auto *p=obs_source_properties(f);check(std::string(obs_property_description(obs_properties_get(p,"status"))).find("스틸 대기")!=std::string::npos,"Filter properties report manual program standby");obs_properties_destroy(p);obs_source_release(f);
   watchPreview=true;previewNoise=0;auto time=obs_source_media_get_time(clip);
   QTimer::singleShot(450,[clip,blank,media,target,time]{
    check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PAUSED&&std::abs(obs_source_media_get_time(clip)-time)<40&&clipHash(clip)==firstHash,"Real program still stays fixed until Play");check(previewNoise==0,"Real program standby is exactly silent on all channels");watchPreview=false;auto sound=programSound.load();obs_source_media_play_pause(clip,false);
    QTimer::singleShot(600,[clip,blank,media,target,sound]{
     check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PLAYING&&obs_source_media_get_time(clip)>target+200,"Real user Play resumes from standby cue");check(clipHash(clip)!=firstHash,"Real user Play advances GPU video");check(programSound>sound+1000,"Real user Play restores non-silent program audio");
     auto leaveProgram=[clip,blank,media,target]{
      obs_frontend_set_current_preview_scene(obs_scene_get_source(blank));obs_frontend_preview_program_trigger_transition();
      QTimer::singleShot(1800,[clip,blank,media,target]{
       check(previewReady(clip,target),"Real program exit restores silent preview cue");obs_frontend_set_current_preview_scene(obs_scene_get_source(media));obs_frontend_preview_program_trigger_transition();
       QTimer::singleShot(220,[clip,blank,media,target]{check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PLAYING&&obs_source_media_get_time(clip)>target+40,"Next real preview transition auto plays without an extra Play command");finish(clip,blank,media);});
      });
     };
     if(standbyIn){leaveProgram();return;}
     obs_source_media_play_pause(clip,true);
     QTimer::singleShot(180,[clip,leaveProgram]{
      const auto held=clipHash(clip);
      check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PAUSED,"Manual Pause enters program standby");
      previewNoise=0;watchPreview=true;
      QTimer::singleShot(180,[clip,held,leaveProgram]{
       check(clipHash(clip)==held&&previewNoise==0,"Manual Pause holds the current frame in silence");
       watchPreview=false;
       obs_source_media_play_pause(clip,false);
       QTimer::singleShot(180,[clip,held,leaveProgram]{
        check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PLAYING&&clipHash(clip)!=held,"Manual Play resumes the paused picture");
        leaveProgram();
       });
      });
     });
    });
   });
  });
 });
}
static void setRange(obs_source_t *clip,double in,double out){auto *f=obs_source_get_filter_by_name(clip,"Cue Control");auto *s=obs_data_create();obs_data_set_double(s,"in_seconds",in);obs_data_set_double(s,"out_seconds",out);obs_source_update(f,s);obs_data_release(s);obs_source_release(f);}
static void resetRange(obs_source_t *clip){auto *f=obs_source_get_filter_by_name(clip,"Cue Control");auto *p=obs_source_properties(f);obs_property_button_clicked(obs_properties_get(p,"reset_range"),f);obs_properties_destroy(p);obs_source_release(f);}
static void replayTest(obs_source_t *clip,obs_scene_t *blank,obs_scene_t *media){
 const int64_t target=(!replayEof||replayIn)?500:0;const int64_t end=replayEof?obs_source_media_get_duration(clip):2000;
 check(previewReady(clip,target),"Replay test starts from silent preview cue");watchPreview=false;obs_frontend_preview_program_trigger_transition();
 QTimer::singleShot(replayEof?3500:2500,[clip,blank,media,target,end]{
  auto complete=[clip]{return obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PAUSED;};check(complete(),"Actual program reaches Out or native EOF");auto picture=clipHash(clip);check(programImage(),"Actual completed program retains a non-black picture");watchPreview=true;previewNoise=0;
  QTimer::singleShot(300,[clip,blank,media,target,end,picture]{
   check(clipHash(clip)==picture,"Completion holds final picture until explicit Play");check(previewNoise==0,"Completed program is exactly silent");watchPreview=false;auto sound=programSound.load();obs_source_media_play_pause(clip,false);
   QTimer::singleShot(1100,[clip,blank,media,target,end,picture,sound]{
    auto time=obs_source_media_get_time(clip);blog(LOG_INFO,"[FILTER-UI] Replay observation state=%d time=%lld target=%lld",obs_source_media_get_state(clip),(long long)time,(long long)target);check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PLAYING&&time>target+100&&time<end-80,"Play directly after completion restarts first/In range");check(clipHash(clip)!=picture,"Replay advances actual GPU video");check(programSound>sound+1000,"Replay restores real program audio");
    QTimer::singleShot(replayEof?3300:2100,[clip,blank,media,target,end]{
     check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PAUSED,"Second playthrough stops at its end again");if(replayEof)obs_source_media_restart(clip);else obs_source_media_play_pause(clip,false);
     QTimer::singleShot(1100,[clip,blank,media,target,end]{auto t=obs_source_media_get_time(clip);check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PLAYING&&t>target+100&&t<end-80,"Repeated Play or native EOF Restart starts another first/In playthrough");finish(clip,blank,media);});
    });
   });
  });
 });
}
static void resetTest(obs_source_t *clip,obs_scene_t *blank,obs_scene_t *media){
 firstHash=clipHash(clip);setRange(clip,0.5,2);
 QTimer::singleShot(850,[clip,blank,media]{
  blog(LOG_INFO,"[FILTER-UI] Reset In observation state=%d time=%lld",obs_source_media_get_state(clip),(long long)obs_source_media_get_time(clip));check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PAUSED&&std::abs(obs_source_media_get_time(clip)-500)<80,"Preview prepares middle In");check(clipHash(clip)!=firstHash,"Middle In has a different picture");resetRange(clip);
  QTimer::singleShot(850,[clip,blank,media]{
   check(previewReady(clip),"Whole range restores preview zero clock");check(clipHash(clip)==firstHash,"Whole range restores exact first preview picture");watchPreview=false;obs_frontend_preview_program_trigger_transition();
   QTimer::singleShot(350,[clip,blank,media]{check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PLAYING,"Range reset preserves transition auto playback");obs_source_media_stop(clip);
    QTimer::singleShot(850,[clip,blank,media]{check(clipHash(clip)==firstHash,"Program Stop after reset cannot use previous In poster");setRange(clip,0.5,2);
     QTimer::singleShot(850,[clip,blank,media]{check(std::abs(obs_source_media_get_time(clip)-500)<80,"Program still accepts a new In");resetRange(clip);
      QTimer::singleShot(850,[clip,blank,media]{check(clipHash(clip)==firstHash,"Whole range restores program standby first picture");watchPreview=true;previewNoise=0;
       QTimer::singleShot(250,[clip,blank,media]{check(previewNoise==0,"Reset program standby remains silent");finish(clip,blank,media);});
      });
     });
    });
   });
  });
 });
}
static std::atomic<uint64_t> realCommand{0};
static std::atomic<bool> realAudioSeen{false};
static std::atomic<int> loopInPictures{0};
static void realVideo(void *,video_data *frame){
 const auto command=realCommand.load(),now=os_gettime_ns();
 if(!command||now-command>(qEnvironmentVariableIsSet("FILTER_TEST_LONG")?12000000000ull:qEnvironmentVariableIsSet("FILTER_TEST_LOOP")?3000000000ull:450000000ull))return;
 uint64_t hash=14695981039346656037ull;
 unsigned sum=0;
 for(unsigned y=0;y<36;++y)for(unsigned x=0;x<64;++x){
  const auto pixel=frame->data[0][y*frame->linesize[0]+x];
  sum+=pixel;hash=(hash^pixel)*1099511628211ull;
 }
 blog(LOG_INFO,"[FILTER-REAL] video pts=%llu delivered=%llu hash=%llu luma=%u",
      (unsigned long long)frame->timestamp,(unsigned long long)now,(unsigned long long)hash,sum/(64*36));
 // Recorded cache-frame references for the portrait and landscape test profiles.
 if(qEnvironmentVariableIsSet("FILTER_TEST_LONG")&&(hash==18368911847661096589ull||hash==3899586318413795039ull))++loopInPictures;
}
static void realAudio(void *,size_t,audio_data *audio){
 const auto command=realCommand.load(),now=os_gettime_ns();
 if(!command||now-command>450000000||realAudioSeen||!audio->data[0])return;
 for(uint32_t i=0;i<audio->frames;++i){
  if(std::abs(reinterpret_cast<const float*>(audio->data[0])[i])<0.035f)continue;
  const auto pts=audio->timestamp+uint64_t(i)*1000000000/48000;
  if(pts<command)continue;
  realAudioSeen=true;
  blog(LOG_INFO,"[FILTER-REAL] audio pts=%llu delivered=%llu",(unsigned long long)pts,(unsigned long long)now);
  break;
 }
}
static void realCut(obs_source_t *clip,obs_scene_t *blank,obs_scene_t *media){
 const auto target=qEnvironmentVariableIsSet("FILTER_TEST_TRIMMED_COPY")?0:9625;
 if(qEnvironmentVariableIsSet("FILTER_TEST_CUT_DURING_PREVIEW_PLAY"))
  check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PLAYING,"Preview plays before real-file Cut");
 else
  check(previewReady(clip,target),"Real-file In is armed in preview");
 check(obs_source_get_width(clip)>0&&obs_source_get_height(clip)>0,"Real-file preview has a decoded video frame");
 blog(LOG_INFO,"[FILTER-REAL] preview source=%ux%u hash=%llu",obs_source_get_width(clip),obs_source_get_height(clip),(unsigned long long)clipHash(clip));
 const video_scale_info format={VIDEO_FORMAT_I420,64,36,VIDEO_RANGE_PARTIAL,VIDEO_CS_709};
 const audio_convert_info mix={48000,AUDIO_FORMAT_FLOAT_PLANAR,SPEAKERS_STEREO,false};
 obs_add_raw_video_callback(&format,realVideo,nullptr);
 obs_add_raw_audio_callback(0,&mix,realAudio,nullptr);
 previewNoise=0;watchPreview=true;
 obs_source_add_audio_capture_callback(clip,captureAudio,nullptr);
 QTimer::singleShot(300,[clip,blank,media]{
  check(previewNoise==0,"Real-file preview is silent before Cut");
  watchPreview=false;
  realAudioSeen=false;realCommand=os_gettime_ns();
  blog(LOG_INFO,"[FILTER-REAL] Cut command=%llu",(unsigned long long)realCommand.load());
  obs_frontend_preview_program_trigger_transition();
  QTimer::singleShot(500,[clip,blank,media]{
   if(qEnvironmentVariableIsSet("FILTER_TEST_LONG")){
    auto *timer=new QTimer(qApp);
    const bool loop=qEnvironmentVariableIsSet("FILTER_TEST_LOOP");
    QObject::connect(timer,&QTimer::timeout,[timer,clip,loop,peak=int64_t(0),nativeAdvanced=false]()mutable{
     auto *filter=obs_source_get_filter_by_name(clip,"Cue Control");
     calldata_t d={};proc_handler_call(obs_source_get_proc_handler(filter),"cue_metrics",&d);
     peak=std::max<int64_t>(peak,calldata_int(&d,"range_cache_bytes"));calldata_free(&d);obs_source_release(filter);
     nativeAdvanced|=obs_source_media_get_time(clip)>9850;
     const auto sampleUntil=qEnvironmentVariableIsSet("FILTER_TEST_EXTENDED")?25200000000ull:loop?11000000000ull:5200000000ull;
     if(os_gettime_ns()-realCommand.load()<sampleUntil)return;
     check(!nativeAdvanced&&peak>0&&peak<=96*1024*1024,"Rolling cache stays bounded and native fallback is unused");
     blog(LOG_INFO,"[LONG-CACHE] peak_bytes=%lld",(long long)peak);
     timer->stop();timer->deleteLater();
    });
    timer->start(40);
   }
   auto *program=obs_frontend_get_current_scene();
   blog(LOG_INFO,"[FILTER-REAL] program matches=%d source hash=%llu",program==obs_scene_get_source(media),(unsigned long long)clipHash(clip));
   obs_source_release(program);
   check(programImage(),"Real-file Cut program GPU output is non-black");
   if(qEnvironmentVariableIsSet("FILTER_TEST_LOOP")){
    const auto sound=programSound.load();
    QTimer::singleShot(qEnvironmentVariableIsSet("FILTER_TEST_LONG")?11250:2250,[clip,blank,media,sound]{
     check(programSound.load()>sound+1000,"Program audio continues across range loops");
     if(qEnvironmentVariableIsSet("FILTER_TEST_LONG"))check(loopInPictures>=2,"Two long-range loops return to the measured In image");
     obs_remove_raw_video_callback(realVideo,nullptr);
     obs_remove_raw_audio_callback(0,realAudio,nullptr);
     obs_source_remove_audio_capture_callback(clip,captureAudio,nullptr);
     finish(clip,blank,media);
    });
    return;
   }
   if(qEnvironmentVariableIsSet("FILTER_TEST_CUT_ONLY")){
    QTimer::singleShot(qEnvironmentVariableIsSet("FILTER_TEST_EXTENDED")?25200:qEnvironmentVariableIsSet("FILTER_TEST_LONG")?5100:850,Qt::PreciseTimer,[clip,blank,media]{
     const auto outPicture=clipHash(clip);
     previewNoise=0;watchPreview=true;
     QTimer::singleShot(250,[clip,blank,media,outPicture]{
     const auto time=obs_source_media_get_time(clip);
     blog(LOG_INFO,"[FILTER-REAL] Out state=%d cursor=%lld",obs_source_media_get_state(clip),(long long)time);
     auto *filter=obs_source_get_filter_by_name(clip,"Cue Control");
     auto *properties=obs_source_properties(filter);
     const std::string status=obs_property_description(obs_properties_get(properties,"status"));
     obs_properties_destroy(properties);
     obs_source_release(filter);
     check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PAUSED&&status.find("Out 도달")!=std::string::npos,"Real-file range stops at Out");
     check(clipHash(clip)==outPicture&&previewNoise==0,"Real-file Out holds its last picture in silence");
     obs_remove_raw_video_callback(realVideo,nullptr);
     obs_remove_raw_audio_callback(0,realAudio,nullptr);
     obs_source_remove_audio_capture_callback(clip,captureAudio,nullptr);
     finish(clip,blank,media);
     });
    });
    return;
   }
   obs_source_media_stop(clip);
   QTimer::singleShot(1300,[]{previewNoise=0;watchPreview=true;});
   QTimer::singleShot(1600,[clip,blank,media]{
    check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PAUSED,"Real-file program is paused before Play");
    check(obs_source_get_width(clip)>0&&obs_source_get_height(clip)>0,"Real-file program standby has a decoded video frame");
    check(previewNoise==0,"Real-file program standby is silent before Play");
    watchPreview=false;
    blog(LOG_INFO,"[FILTER-REAL] standby source=%ux%u hash=%llu",obs_source_get_width(clip),obs_source_get_height(clip),(unsigned long long)clipHash(clip));
    realAudioSeen=false;realCommand=os_gettime_ns();
    blog(LOG_INFO,"[FILTER-REAL] Play command=%llu",(unsigned long long)realCommand.load());
    obs_source_media_play_pause(clip,false);
    QTimer::singleShot(500,[clip,blank,media]{
     obs_remove_raw_video_callback(realVideo,nullptr);
     obs_remove_raw_audio_callback(0,realAudio,nullptr);
     obs_source_remove_audio_capture_callback(clip,captureAudio,nullptr);
     finish(clip,blank,media);
    });
   });
  });
 });
}
static void previewPlayTest(obs_source_t *clip,obs_scene_t *blank,obs_scene_t *media){
 const auto still=clipHash(clip);
 const auto target=qEnvironmentVariableIsSet("FILTER_TEST_LONG")?9625:rangeMode?500:0;
 check(previewReady(clip,target),"Preview begins on a still cue");
 obs_source_add_audio_capture_callback(clip,captureAudio,nullptr);
 previewNoise=0;
 if(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_STOPPED)
  obs_source_media_restart(clip);
 else
  obs_source_media_play_pause(clip,false);
 auto *samples=new QTimer(qApp);
 auto advances=std::make_shared<unsigned>(0);
 samples->setTimerType(Qt::PreciseTimer);
 QObject::connect(samples,&QTimer::timeout,[clip,advances,last=still]()mutable{
  if(obs_source_media_get_state(clip)!=OBS_MEDIA_STATE_PLAYING)return;
  const auto picture=clipHash(clip);
  if(picture!=last){++*advances;last=picture;}
 });
 samples->start(33);
 QTimer::singleShot(700,[clip,blank,media,still,target,samples,advances]{
  samples->stop();samples->deleteLater();
  const auto state=obs_source_media_get_state(clip);
  blog(LOG_INFO,"[FILTER-UI] Manual Play observation state=%d time=%lld picture_changes=%u",
       state,(long long)obs_source_media_get_time(clip),*advances);
  check(state==OBS_MEDIA_STATE_PLAYING&&*advances>=2,"Manual Play advances video in preview");
  check(previewNoise==0,"Manual preview playback stays silent");
  obs_source_media_play_pause(clip,true);
  QTimer::singleShot(200,[clip,blank,media,still,target]{
   const auto held=clipHash(clip);
   QTimer::singleShot(200,[clip,blank,media,held,still,target]{
    check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PAUSED&&clipHash(clip)==held,"Manual Pause holds the preview picture");
    obs_source_media_stop(clip);
    QTimer::singleShot(1600,[clip,blank,media,still,target]{
     check(previewReady(clip,target)&&clipHash(clip)==still,"Preview Stop restores the cue");
     obs_source_remove_audio_capture_callback(clip,captureAudio,nullptr);
     finish(clip,blank,media);
    });
   });
  });
 });
}
static void previewEofTest(obs_source_t *clip,obs_scene_t *blank,obs_scene_t *media){
 check(previewReady(clip,0),"Preview starts on the first frame");
 obs_source_media_play_pause(clip,false);
 QTimer::singleShot(3800,[clip,blank,media]{
  check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_ENDED,"Preview EOF stays ended");
  const auto last=clipHash(clip);
  QTimer::singleShot(650,[clip,blank,media,last]{
   check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_ENDED&&clipHash(clip)==last,"Preview EOF holds the final frame without recuing");
   obs_source_media_stop(clip);
   QTimer::singleShot(1600,[clip,blank,media]{
    check(previewReady(clip,0),"Stop after preview EOF restores the cue");
    finish(clip,blank,media);
   });
  });
 });
}
static void previewControlsTest(obs_source_t *clip,obs_scene_t *blank,obs_scene_t *media,obs_sceneitem_t *item){
 auto *window=static_cast<QWidget*>(obs_frontend_get_main_window());
 QPushButton *play=nullptr;
 for(auto *candidate:window->findChildren<QPushButton*>("playPauseButton")){
  if(candidate->isVisible()){play=candidate;break;}
 }
 check(play&&play->isVisible(),"OBS media toolbar Play button is visible");
 if(!play||!play->isVisible()){finish(clip,blank,media);return;}
 const QPointer<QPushButton> button=play;
 const bool resizeTest=qEnvironmentVariableIsSet("FILTER_TEST_RESIZE");
 if(!resizeTest)obs_source_media_stop(clip);
 else{
  vec2 scale={0.45f,0.45f};
  obs_sceneitem_set_scale(item,&scale);
 }
 QTimer::singleShot(100,[clip,blank,media,button,item,resizeTest]{
  if(!button){check(false,"Toolbar stays present");finish(clip,blank,media);return;}
  auto *poll=new QTimer(qApp);
  auto last=std::make_shared<QString>();
  auto changes=std::make_shared<QStringList>();
  auto previousTime=std::make_shared<int64_t>(-1);
  auto previousSlider=std::make_shared<int>(-1);
  auto reversals=std::make_shared<int>(0);
  auto sliderReversals=std::make_shared<int>(0);
  const auto started=os_gettime_ns();
  QObject::connect(poll,&QTimer::timeout,poll,[clip,button,last,changes,previousTime,previousSlider,reversals,sliderReversals,started]{
   const auto icon=button&&button->isVisible()?button->property("class").toString():QString("hidden");
   if(icon!=*last){
    *last=icon;changes->append(icon);
    blog(LOG_INFO,"[FILTER-UI] Toolbar t=%llu ms icon=%s state=%d cursor=%lld",
         (unsigned long long)((os_gettime_ns()-started)/1000000),qPrintable(icon),
         obs_source_media_get_state(clip),(long long)obs_source_media_get_time(clip));
   }
   if(icon!="icon-media-pause")return;
   const auto time=obs_source_media_get_time(clip);
   if(*previousTime>=0&&time+40<*previousTime)++*reversals;
   *previousTime=time;
   auto *slider=button->parentWidget()->findChild<QSlider*>("slider");
   if(slider){
    if(*previousSlider>=0&&slider->value()<*previousSlider)++*sliderReversals;
    *previousSlider=slider->value();
   }
  });
  poll->start(5);
  if(resizeTest){
   if(qEnvironmentVariableIsSet("FILTER_TEST_NATIVE_RESTART"))obs_source_media_restart(clip);
   else button->click();
   QTimer::singleShot(1000,poll,[item]{
    vec2 scale={0.23f,0.23f};
    obs_sceneitem_set_scale(item,&scale);
   });
  }else obs_source_media_play_pause(clip,false);
  const auto sampleMs=qEnvironmentVariableIsSet("FILTER_TEST_REAL_FILE")?4500:800;
  QTimer::singleShot(sampleMs,[clip,blank,media,poll,changes,reversals,sliderReversals,previousTime,previousSlider,sampleMs]{
   poll->stop();poll->deleteLater();
   blog(LOG_INFO,"[FILTER-UI] Play button icons: %s",qPrintable(changes->join(", ")));
   const auto playing=changes->indexOf("icon-media-pause");
   check(playing>=0&&playing==changes->size()-1,"Toolbar stays in playing state after manual Play");
   check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PLAYING,"Preview remains playing");
   blog(LOG_INFO,"[FILTER-UI] Clock reversals=%d final=%lld slider reversals=%d final=%d",*reversals,(long long)*previousTime,*sliderReversals,*previousSlider);
   check(!*reversals&&!*sliderReversals,"Preview clock and slider progress without rewinding");
   if(sampleMs>800)check(*previousTime>3000&&*previousSlider>0,"Preview clock and visible slider advance over several seconds");
   finish(clip,blank,media);
  });
 });
}
#include <QAction>
#include <QListWidget>
#include <QMessageBox>
#include <QCheckBox>
#include <QComboBox>
#include <QTreeWidget>
#include <QLineEdit>
static int cueCount(obs_source_t *s){
 int n=0;obs_source_enum_filters(s,[](obs_source_t*,obs_source_t *f,void *p){
  if(!strcmp(obs_source_get_unversioned_id(f),"sunjoo_media_cue_control"))++*static_cast<int*>(p);
 },&n);return n;
}
static obs_source_t *newMedia(const char *name){
 auto *settings=obs_data_create();obs_data_set_string(settings,"local_file",TEST_FILE);
 obs_data_set_bool(settings,"is_local_file",true);obs_data_set_bool(settings,"close_when_inactive",true);
 auto *s=obs_source_create("ffmpeg_source",name,settings,nullptr);obs_data_release(settings);return s;
}
static void managerTest(){
 auto *host=static_cast<QWidget*>(obs_frontend_get_main_window());
 if(auto *dock=host->findChild<QDockWidget*>("sj-media-cue-manager")){
  dock->setFloating(true);dock->resize(720,880);dock->show();
 }
 auto *root=static_cast<QWidget*>(obs_frontend_get_main_window());
 auto *a=obs_scene_create("Batch A"),*b=obs_scene_create("Batch B");
 auto *live=newMedia("Protected");obs_scene_add(a,live);
 obs_frontend_set_preview_program_mode(false);obs_frontend_set_current_scene(obs_scene_get_source(a));
 auto *group=obs_scene_add_group(b,"Batch group");
 auto *nested=obs_scene_create("Nested");obs_scene_add(b,obs_scene_get_source(nested));
 for(int i=0;i<40;++i){
  auto *s=newMedia(("Batch "+std::to_string(i)).c_str());
  obs_scene_add(i==0?obs_sceneitem_group_get_scene(group):b,s);
  if(i==1)obs_scene_add(nested,s);
  if(i==2){auto *f=obs_source_create_private("sunjoo_media_cue_control","Keep custom name",nullptr);
   auto *saved=obs_data_create();obs_data_set_double(saved,"in_seconds",0.25);obs_source_update(f,saved);obs_data_release(saved);
   obs_source_filter_add(s,f);obs_source_release(f);}
  obs_source_release(s);
 }
 QTimer::singleShot(1800,[=]{
  auto *dock=root->findChild<QDockWidget*>("sj-media-cue-manager");
  auto *d=dock?dock->findChild<QWidget*>("cueManager"):nullptr;
  check(d!=nullptr,"OBS dock registered");
  if(!d){obs_scene_release(nested);finish(live,a,b);return;}
  auto *tree=d->findChild<QTreeWidget*>();
  auto countRows=[tree]{int count=0;for(int n=0;n<tree->topLevelItemCount();n++)if(tree->topLevelItem(n)->data(0,Qt::UserRole).isValid())++count;return count;};
  bool off=true;for(auto *c:d->findChildren<QCheckBox*>())off&=!c->isChecked();
  check(off&&d->findChild<QSpinBox*>("speed_percent")->value()==100,"Unchecked defaults and speed 100");
  check(countRows()==41,"40 sources including group and shared reference plus live source");
  auto *scope=d->findChild<QComboBox*>();scope->setCurrentIndex(1);
  check(countRows()==1,"Non-studio preview scope follows current scene");
  scope->setCurrentIndex(2);auto *scenes=d->findChild<QListWidget*>();
  for(int j=0;j<scenes->count();++j)if(scenes->item(j)->text()=="Nested")scenes->item(j)->setCheckState(Qt::Checked);
  auto *search=d->findChild<QLineEdit*>("cueSearch");search->setText("Batch");
  check(countRows()==1,"Scene scope limits nested selection");scope->setCurrentIndex(0);search->setText("Batch 39");
  check(countRows()==1,"Search by source");search->clear();
  auto *all=d->findChild<QPushButton*>("cueAll");auto *apply=d->findChild<QPushButton*>("cueApply");
  all->click();apply->click();
  QTimer::singleShot(1400,[=]{
   bool ok=true;
   for(int i=0;i<40;++i){auto *s=obs_get_source_by_name(("Batch "+std::to_string(i)).c_str());ok&=s&&cueCount(s)==1;obs_source_release(s);}
   check(ok,"Batch adds exactly one filter per unique source");
   auto click=[d](const char *name){d->findChild<QPushButton*>(name)->click();};
   click("cueListToggle");
   auto *list=d->findChild<QListWidget*>("cuePlaylist");
   for(int i=0;i<tree->topLevelItemCount();++i){
    auto *row=tree->topLevelItem(i);
    row->setCheckState(0,(row->text(0)=="Batch 3"||row->text(0)=="Batch 4")?Qt::Checked:Qt::Unchecked);
   }
   click("cueEnqueue");click("cueEnqueue");
   check(list->count()==2,"Playlist ignores duplicate entries");
   if(list->count()==2){
    auto *second=list->item(1);list->setCurrentRow(1);click("cueUp");
    check(list->item(0)==second,"Playlist reorder");
    click("cueDrop");check(list->count()==1,"Playlist remove");
    list->setCurrentRow(0);click("cuePrime");obs_frontend_save();
   }
   click("cueListToggle");
   auto *keep=obs_get_source_by_name("Batch 2");auto *old=obs_source_get_filter_by_name(keep,"Keep custom name");
   auto *settings=old?obs_source_get_settings(old):nullptr;
   check(settings&&obs_data_get_double(settings,"in_seconds")==0.25,"Existing named filter and In preserved");
   obs_data_release(settings);obs_source_release(old);obs_source_release(keep);
   check(obs_source_active(live)&&!cueCount(live),"Program protected");
   auto *autoBox=d->findChild<QCheckBox*>("cueAuto");
   check(!autoBox->isChecked(),"Auto off by default");autoBox->click();
   auto *extra=newMedia("Automatic");obs_scene_add(b,extra);
   search->setText("Batch 2");auto *item=tree->findItems("Batch 2",Qt::MatchExactly).value(0);
   if(item){
    item->setCheckState(0,Qt::Checked);
    tree->itemClicked(item,0);
    for(auto key:{"looping","clear_on_media_end","hw_decode","linear_alpha"})d->findChild<QCheckBox*>(key)->click();
    d->findChild<QSpinBox*>("speed_percent")->setValue(125);
    d->findChild<QPushButton*>("cueNativeApply")->click();
   }
   QTimer::singleShot(850,[=]{
    auto *test=obs_get_source_by_name("Batch 2");
    auto *opts=obs_source_get_settings(test);bool valid=obs_data_get_int(opts,"speed_percent")==125;
    for(auto key:{"looping","clear_on_media_end","hw_decode","linear_alpha"})valid&=obs_data_get_bool(opts,key);
    blog(LOG_INFO,"[FILTER-UI] loop=%d hw=%d clear=%d alpha=%d speed=%lld",int(obs_data_get_bool(opts,"looping")),int(obs_data_get_bool(opts,"hw_decode")),int(obs_data_get_bool(opts,"clear_on_media_end")),int(obs_data_get_bool(opts,"linear_alpha")),obs_data_get_int(opts,"speed_percent"));
    check(valid,"Native media settings retained");
    obs_data_release(opts);obs_source_release(test);
    check(d->findChild<QWidget*>("sunjoo_cue_editor")!=nullptr,"Embedded range editor");
    auto *reset=d->findChild<QPushButton*>("cueNativeReset");
    reset->click();
    auto *guard=d->findChild<QCheckBox*>("cueLock");guard->click();
    check(!d->findChild<QPushButton*>("cueNativeApply")->isEnabled(),"Manual editing lock");
    guard->click();
    d->findChild<QPushButton*>("cueNativeApply")->click();
    auto *again=obs_get_source_by_name("Batch 2");auto *config=obs_source_get_settings(again);
    bool resetOk=obs_data_get_int(config,"speed_percent")==100;
    for(auto key:{"looping","clear_on_media_end","hw_decode","linear_alpha"})resetOk&=!obs_data_get_bool(config,key);
    check(resetOk,"All options off and speed 100 after reset");
    obs_data_release(config);obs_source_release(again);
    check(d->findChild<QWidget*>("cue_timeline")->property("thumbnail_count").toInt()>0,"Filmstrip generated");
    check(d->findChild<QWidget*>("cue_timeline")->property("waveform_bins").toInt()>0,"Waveform generated");
    check(list->count()==1&&list->item(0)->text().contains("첫 화면 준비 완료"),"Playlist preloaded first frame");
    check(cueCount(extra)==1,"Automatic filter added");autoBox->click();
    dock->grab().save(qEnvironmentVariable("SJ_CUE_SHOT"));search->setText("Batch 39");all->click();
    QTimer::singleShot(100,[]{if(auto *m=qobject_cast<QMessageBox*>(QApplication::activeModalWidget()))m->button(QMessageBox::Yes)->click();});
    d->findChild<QPushButton*>("cueRemove")->click();
    auto *s=obs_get_source_by_name("Batch 39");check(s&&!cueCount(s)&&cueCount(extra)==1,"Scoped removal leaves unselected source intact");obs_source_release(s);
    dock->close();dock->show();check(d->isVisible(),"Reopen dock");obs_source_release(extra);obs_scene_release(nested);finish(live,a,b);
   });
  });
 });
}
static void run(){
 if(qEnvironmentVariableIsSet("FILTER_TEST_RESTORE")){
  QTimer::singleShot(1600,[]{
   auto *list=static_cast<QWidget*>(obs_frontend_get_main_window())->findChild<QListWidget*>("cuePlaylist");
   check(list&&list->count()==1&&list->item(0)->text().contains("Batch 3"),"Playlist restored on restart");
   finish(nullptr,nullptr,nullptr);
  });return;
 }
 if(qEnvironmentVariableIsSet("FILTER_TEST_MANAGER")){managerTest();return;}
 hostBaseline=qEnvironmentVariableIsSet("CUE_HOST_BASELINE");
 replayMode=(qEnvironmentVariableIntValue("FILTER_TEST_REPLAY")==1);replayEof=(qEnvironmentVariableIntValue("FILTER_TEST_EOF")==1);replayIn=(qEnvironmentVariableIntValue("FILTER_TEST_REPLAY_IN")==1);resetMode=(qEnvironmentVariableIntValue("FILTER_TEST_RESET")==1);
 editorMode=(qEnvironmentVariableIntValue("FILTER_TEST_EDITOR")==1);
 standbyMode=(qEnvironmentVariableIntValue("FILTER_TEST_STANDBY")==1);standbyIn=(qEnvironmentVariableIntValue("FILTER_TEST_STANDBY_IN")==1);
 auto *settings=obs_data_create();obs_data_set_string(settings,"local_file",(editorMode||standbyMode)?((qEnvironmentVariableIntValue("FILTER_TEST_FRACTIONAL")==1)?TEST_FRACTIONAL_FILE:(qEnvironmentVariableIntValue("FILTER_TEST_WEBM")==1)?TEST_EDITOR_WEBM_FILE:TEST_EDITOR_FILE):((qEnvironmentVariableIntValue("FILTER_TEST_WEBM")==1)?TEST_WEBM_FILE:TEST_FILE));
 obs_data_set_bool(settings,"is_local_file",true);obs_data_set_bool(settings,"clear_on_media_end",false);
 const bool firstCue=qEnvironmentVariableIsSet("FILTER_TEST_FIRST_CUE");
 const bool warmTest=firstCue&&qEnvironmentVariableIsSet("FILTER_TEST_WARM");
 auto *warmCpu=warmTest?os_cpu_usage_info_start():nullptr;
 const auto warmBase=warmTest?os_get_proc_resident_size():0;
 if(qEnvironmentVariableIsSet("FILTER_TEST_HD"))obs_data_set_string(settings,"local_file",TEST_HD_FILE);
 const bool scriptCue=firstCue&&qEnvironmentVariableIsSet("FILTER_TEST_READYTOCUE");
 if(scriptCue)obs_data_set_bool(settings,"restart_on_activate",true);
 if(qEnvironmentVariableIsSet("FILTER_TEST_NO_STILL_CACHE"))obs_data_set_string(settings,"ffmpeg_options","probesize=500000");
 if(editorMode||qEnvironmentVariableIsSet("FILTER_TEST_LOOP"))obs_data_set_bool(settings,"looping",true);
 const auto realFile=qEnvironmentVariable("FILTER_TEST_REAL_FILE").toUtf8();
 if(!realFile.isEmpty())obs_data_set_string(settings,"local_file",realFile.constData());
 auto *clip=obs_source_create("ffmpeg_source","Media Cue Filter UI test",settings,nullptr);obs_data_release(settings);
 previewAudioMode=(qEnvironmentVariableIntValue("FILTER_TEST_PREVIEW_AUDIO")==1);
 if(editorMode)watchPreview=false;
 if(clip&&(previewAudioMode||editorMode||standbyMode||replayMode||resetMode))obs_source_add_audio_capture_callback(clip,captureAudio,nullptr);
 rangeMode=(qEnvironmentVariableIntValue("FILTER_TEST_RANGE")==1);
 auto *rangeSettings=obs_data_create();if(rangeMode||standbyIn||(replayMode&&(!replayEof||replayIn))){obs_data_set_double(rangeSettings,"in_seconds",0.5);obs_data_set_double(rangeSettings,"out_seconds",standbyIn?2.0:replayMode?(replayEof?0.0:2.0):1.2);}
 if(!realFile.isEmpty()&&!qEnvironmentVariableIsSet("FILTER_TEST_PREVIEW_CONTROLS")){
  const bool trimmed=qEnvironmentVariableIsSet("FILTER_TEST_TRIMMED_COPY");
  obs_data_set_double(rangeSettings,"in_seconds",trimmed?0.0:9.625);
  obs_data_set_double(rangeSettings,"out_seconds",qEnvironmentVariableIsSet("FILTER_TEST_EXTENDED")?35.0:qEnvironmentVariableIsSet("FILTER_TEST_LONG")?15.0:trimmed?1.125:10.75);
 }
 auto *control=scriptCue?nullptr:obs_source_create("sunjoo_media_cue_control","Cue Control",rangeSettings,nullptr);obs_data_release(rangeSettings);
 if(clip&&control){
  if(qEnvironmentVariableIsSet("FILTER_TEST_NATIVE_RESTART"))obs_source_set_enabled(control,false);
  obs_source_filter_add(clip,control);
 }
 obs_source_release(control);
 check(clip!=nullptr,"Source discovered through real OBS plugin loader");if(!clip){finish(nullptr,nullptr,nullptr);return;}
 auto *blank=obs_scene_create("Cue Blank"),*media=obs_scene_create("Cue Preview");auto *item=obs_scene_add(media,clip);
 std::vector<obs_source_t*> batch;
 if(qEnvironmentVariableIsSet("FILTER_TEST_BATCH")){
  auto *native=obs_source_get_settings(clip);
  auto *trim=obs_data_create();obs_data_set_double(trim,"in_seconds",9.625);obs_data_set_double(trim,"out_seconds",9.875);
  auto *first=obs_source_get_filter_by_name(clip,"Cue Control");obs_source_update(first,trim);obs_source_release(first);
  batch.push_back(clip);
  for(int i=1;i<4;++i){
   const auto label=std::string("Batch clip ")+std::to_string(i);
   auto *extra=obs_source_create("ffmpeg_source",label.c_str(),native,nullptr);
   auto *filter=obs_source_create("sunjoo_media_cue_control","Cue Control",trim,nullptr);
   obs_source_filter_add(extra,filter);obs_source_release(filter);
   obs_sceneitem_set_order(obs_scene_add(media,extra),OBS_ORDER_MOVE_BOTTOM);
   batch.push_back(extra);obs_source_release(extra);
  }
  obs_data_release(trim);obs_data_release(native);
  for(auto *s:batch)obs_source_add_audio_capture_callback(s,captureAudio,nullptr);
 }
 obs_video_info vi={};obs_get_video_info(&vi);vec2 scale={};scale.x=scale.y=std::min(float(vi.base_width)/320,float(vi.base_height)/180);obs_sceneitem_set_scale(item,&scale);
 // Studio Mode duplicates the program scene on entry. The fixture must be
 // complete before the copy so the outgoing side of the Fade really is white.
 if(firstCue)addFadeBackground(blank);
 obs_frontend_set_preview_program_mode(false);obs_frontend_set_current_scene(obs_scene_get_source(blank));
 obs_frontend_set_preview_program_mode(true);
 if(!firstCue)obs_frontend_set_current_preview_scene(obs_scene_get_source(media));
 if(!batch.empty()){
  auto *timer=new QTimer(qApp);
  const auto start=os_gettime_ns();
  auto *cpu=os_cpu_usage_info_start();
  QObject::connect(timer,&QTimer::timeout,[timer,batch,cpu,start,peak=0.0,last=start,seen=std::vector<bool>(batch.size())]()mutable{
   const auto now=os_gettime_ns();
   if(now-last>=50000000){peak=std::max(peak,os_cpu_usage_info_query(cpu));last=now;}
   bool all=true;
   for(size_t i=0;i<batch.size();++i){
    auto *f=obs_source_get_filter_by_name(batch[i],"Cue Control");
    auto *p=obs_source_properties(f);std::string status=obs_property_description(obs_properties_get(p,"status"));
    obs_properties_destroy(p);obs_source_release(f);
    if(status.find("준비 중")!=std::string::npos)seen[i]=true;
    all&=seen[i]&&status.find("프리뷰 대기")!=std::string::npos;
   }
   if(!all&&now-start<1500000000)return;
   blog(LOG_INFO,"[BATCH] last_ms=%.2f peak_cpu=%.3f",double(now-start)/1e6,peak);
   check(all,"All four selected In frames ready");
   for(auto *s:batch){
    check(clipHash(s)==4001180104363866552ull,"Grouped preparation returns reference In still");
    obs_source_remove_audio_capture_callback(s,captureAudio,nullptr);
   }
   check(previewNoise==0,"All four previews silent during preparation");
   os_cpu_usage_info_destroy(cpu);timer->stop();timer->deleteLater();
  });
  timer->setTimerType(Qt::PreciseTimer);timer->start(10);
 }
 if(qEnvironmentVariableIsSet("FILTER_TEST_PREP_METRICS")){
  auto *timer=new QTimer(qApp);
  auto cpu=os_cpu_usage_info_start();
  const auto start=os_gettime_ns(),base=os_get_proc_resident_size();
  QObject::connect(timer,&QTimer::timeout,[timer,cpu,start,base,peak=base,seen=false,clip]()mutable{
   auto *filter=obs_source_get_filter_by_name(clip,"Cue Control");
   auto *props=obs_source_properties(filter);
   std::string status=obs_property_description(obs_properties_get(props,"status"));
   obs_properties_destroy(props);obs_source_release(filter);
   peak=std::max(peak,os_get_proc_resident_size());
   seen|=status.find("준비 중")!=std::string::npos;
   const auto ms=(os_gettime_ns()-start)/1e6;
   const bool ready=seen&&status.find("프리뷰 대기")!=std::string::npos;
   if(!ready&&ms<1600)return;
   check(ready,"Observed preview preparation complete");
   blog(LOG_INFO,"[CUE-BENCH] ms=%.2f cpu=%.3f peak_delta_mib=%.2f",ms,os_cpu_usage_info_query(cpu),double(peak-base)/1048576);
   os_cpu_usage_info_destroy(cpu);timer->stop();timer->deleteLater();
  });
  timer->start(10);
 }
 if(qEnvironmentVariableIsSet("FILTER_TEST_PREVIEW_CONTROLS")){
  auto *window=static_cast<QWidget*>(obs_frontend_get_main_window());
  window->showNormal();
  window->resize(1400,900);
  obs_sceneitem_select(item,true);
  QTimer::singleShot(200,window,[window]{
   auto *sources=window->findChild<QAbstractItemView*>("sources");
   if(sources&&sources->model()->rowCount())sources->setCurrentIndex(sources->model()->index(0,0));
  });
 }
 obs_frontend_source_list list={};obs_frontend_get_transitions(&list);
 for(size_t i=0;i<list.sources.num;++i)if(!strcmp(obs_source_get_id(list.sources.array[i]),realFile.isEmpty()&&!qEnvironmentVariableIsSet("FILTER_TEST_LOOP_CUT")?"fade_transition":"cut_transition"))obs_frontend_set_current_transition(list.sources.array[i]);
 obs_frontend_source_list_free(&list);
 const int fadeDuration=qEnvironmentVariableIntValue("FILTER_TEST_FADE_DURATION");
 obs_frontend_set_transition_duration(firstCue&&fadeDuration>0?fadeDuration:600);
 if(firstCue){
  // Studio Mode can still be transitioning into the outgoing blank scene.
  // Settle that setup transition BEFORE selecting the measured preview.
  // The early test still triggers its Take immediately on the first image.
  if(qEnvironmentVariableIsSet("FILTER_TEST_FIRST_CUE_EARLY")||qEnvironmentVariableIsSet("FILTER_TEST_WARM"))
   QTimer::singleShot(750,[=]{
    if(warmCpu){
     blog(LOG_INFO,"[WARM] cpu=%.3f delta_mib=%.2f",os_cpu_usage_info_query(warmCpu),(double(os_get_proc_resident_size())-warmBase)/1048576);
     os_cpu_usage_info_destroy(warmCpu);
    }
    if(qEnvironmentVariableIsSet("FILTER_TEST_RETURN")){
     obs_frontend_set_current_preview_scene(obs_scene_get_source(media));
     QTimer::singleShot(1100,[=]{
      const auto reference=clipHash(clip);
      check(previewReady(clip)&&obs_source_get_width(clip),"Initial preview ready before leaving");
      obs_frontend_set_current_preview_scene(obs_scene_get_source(blank));
      QTimer::singleShot(6500,[=]{
       blog(LOG_INFO,"[RETURN] duration=%lld width=%u", (long long)obs_source_media_get_duration(clip),obs_source_get_width(clip));
       firstCueTest(clip,blank,media,item,reference);
      });
     });
    }else firstCueTest(clip,blank,media,item);
   });
  else firstCueTest(clip,blank,media,item);
  return;
 }
 if(!realFile.isEmpty()&&!qEnvironmentVariableIsSet("FILTER_TEST_PREVIEW_CONTROLS")){
  scale.x=scale.y=1;
  obs_sceneitem_set_scale(item,&scale);
  vec2 bounds={float(vi.base_width),float(vi.base_height)};
  obs_sceneitem_set_bounds_type(item,OBS_BOUNDS_SCALE_INNER);
  obs_sceneitem_set_bounds(item,&bounds);
  QTimer::singleShot(1800,[clip,blank,media]{
   if(qEnvironmentVariableIsSet("FILTER_TEST_PREVIEW_PLAY")){previewPlayTest(clip,blank,media);return;}
   if(qEnvironmentVariableIsSet("FILTER_TEST_CUT_DURING_PREVIEW_PLAY")){
    obs_source_media_play_pause(clip,false);
    QTimer::singleShot(350,[clip,blank,media]{realCut(clip,blank,media);});
   }else realCut(clip,blank,media);
  });
  return;
 }
 QTimer::singleShot(1200,[clip,blank,media,item]{
  if(qEnvironmentVariableIsSet("FILTER_TEST_PREVIEW_CONTROLS")){previewControlsTest(clip,blank,media,item);return;}
  if(qEnvironmentVariableIsSet("FILTER_TEST_PREVIEW_EOF")){previewEofTest(clip,blank,media);return;}
  if(qEnvironmentVariableIsSet("FILTER_TEST_PREVIEW_PLAY")){previewPlayTest(clip,blank,media);return;}
  if(standbyMode){standbyTest(clip,blank,media);return;}
  if(replayMode){replayTest(clip,blank,media);return;}if(resetMode){resetTest(clip,blank,media);return;}
  if(editorMode){editorTest(clip,blank,media);return;}
  if(previewAudioMode){firstHash=clipHash(clip);check(previewNoise==0,"Real initial preview preparation is silent");previewAudioVisit(clip,blank,media,10);return;}
  if(rangeMode){
   check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PAUSED&&std::abs(obs_source_media_get_time(clip)-500)<80,"Real range preview holds selected In point");firstHash=clipHash(clip);
   obs_frontend_preview_program_trigger_transition();
   if(qEnvironmentVariableIsSet("FILTER_TEST_LOOP")){
    obs_source_add_audio_capture_callback(clip,captureAudio,nullptr);
    watchPreview=false;
    auto *timer=new QTimer(qApp);
    QObject::connect(timer,&QTimer::timeout,[clip,blank,media,timer,ticks=0,last=int64_t(0),wraps=0,lastPicture=uint64_t(0),lateChanges=0,sound=int64_t(0)]() mutable {
     const auto cursor=obs_source_media_get_time(clip);
     if(cursor+250<last)++wraps;
     last=cursor;
     const auto picture=clipHash(clip);
     if(ticks==60)sound=programSound.load();
     if(ticks>60&&picture!=lastPicture)++lateChanges;
     lastPicture=picture;
     if(++ticks<100)return;
     timer->stop();timer->deleteLater();
     check(lateChanges>5&&programSound.load()>sound+1000,"Loop continues with moving video and audible samples after multiple Out boundaries");
     if(!qEnvironmentVariableIsSet("FILTER_TEST_LOOP_CUT"))check(wraps>=2&&cursor<1350,"Native decoder repeatedly wraps the trimmed range");
     obs_source_remove_audio_capture_callback(clip,captureAudio,nullptr);
     finish(clip,blank,media);
    });
    timer->start(40);
    return;
   }
   QTimer::singleShot(220,[clip]{blog(LOG_INFO,"[FILTER-UI] range transition time=%lld",(long long)obs_source_media_get_time(clip));check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PLAYING&&obs_source_media_get_time(clip)>540,"Real range plays from In during transition");check(clipHash(clip)!=firstHash,"Real range GPU picture advances during transition");});
   QTimer::singleShot(1500,[clip,blank,media]{
    check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PAUSED&&obs_source_media_get_time(clip)>=1150&&obs_source_media_get_time(clip)<1300,"Real range stops at selected Out");
    obs_frontend_set_current_preview_scene(obs_scene_get_source(blank));obs_frontend_preview_program_trigger_transition();
    QTimer::singleShot(900,[clip,blank,media]{
     obs_frontend_set_current_preview_scene(obs_scene_get_source(blank));
     QTimer::singleShot(350,[clip,blank,media]{
      check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_STOPPED,"Real clip absent from BOTH buses is stopped");
      obs_frontend_set_current_preview_scene(obs_scene_get_source(media));
      QTimer::singleShot(1000,[clip,blank,media]{check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PAUSED&&std::abs(obs_source_media_get_time(clip)-500)<80,"Real clip reappears at In after off-screen stop");finish(clip,blank,media);});
     });
    });
   });
   return;
  }
  check(obs_frontend_preview_program_mode_active(),"Real Studio Mode enabled");
  firstHash=clipHash(clip);
  check(previewReady(clip),"Real preview holds first frame paused");
  auto *f=obs_source_get_filter_by_name(clip,"Cue Control");auto *p=obs_source_properties(f);obs_source_release(f);check(p&&obs_properties_get(p,"creator"),"Source status and author/version properties available");obs_properties_destroy(p);
  obs_frontend_preview_program_trigger_transition();
  QTimer::singleShot(220,[clip]{check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PLAYING&&obs_source_media_get_time(clip)>40,"Real Studio fade starts playback before fade completion");check(clipHash(clip)!=firstHash,"GPU picture actually advances during fade, not only media clock");});
  QTimer::singleShot(1000,[clip,blank,media]{
   check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PLAYING&&obs_source_media_get_time(clip)>700,"Real program advances media");
   auto t=obs_source_media_get_time(clip);obs_frontend_set_current_preview_scene(obs_scene_get_source(media));
   QTimer::singleShot(250,[clip,blank,media,t]{
    blog(LOG_INFO,"[FILTER-UI] Shared preview clock before=%lld after=%lld state=%d active=%d",(long long)t,(long long)obs_source_media_get_time(clip),obs_source_media_get_state(clip),obs_source_active(clip));
    check(obs_source_media_get_time(clip)>t+100,"Selecting same live source in preview cannot rewind program");
    check(programImage(),"Real OBS program output contains media pixels (GPU readback)");
    obs_frontend_set_current_preview_scene(obs_scene_get_source(blank));obs_frontend_preview_program_trigger_transition();
    QTimer::singleShot(1000,[clip,blank,media]{
     check(previewReady(clip),"Leaving real program re-arms preview frame zero");
     check(clipHash(clip)==firstHash,"Real preview returns to original first picture exactly");
     obs_frontend_source_list transitions={};obs_frontend_get_transitions(&transitions);bool found=false;
     for(size_t i=0;i<transitions.sources.num;++i)if(!strcmp(obs_source_get_id(transitions.sources.array[i]),"cut_transition")){obs_frontend_set_current_transition(transitions.sources.array[i]);found=true;}
     obs_frontend_source_list_free(&transitions);check(found,"Real CUT transition selected");
     obs_frontend_set_current_preview_scene(obs_scene_get_source(media));obs_frontend_preview_program_trigger_transition();
     QTimer::singleShot(150,[clip,blank,media]{
      check(obs_source_media_get_state(clip)==OBS_MEDIA_STATE_PLAYING&&obs_source_media_get_time(clip)>40,"Real CUT starts media playback");
      obs_frontend_set_current_preview_scene(obs_scene_get_source(blank));obs_frontend_preview_program_trigger_transition();
      QTimer::singleShot(500,[clip,blank,media]{check(previewReady(clip),"Real CUT out re-arms media");finish(clip,blank,media);});
     });
    });
   });
  });
 });
}
static void event(enum obs_frontend_event e,void*){if(e==OBS_FRONTEND_EVENT_FINISHED_LOADING)QTimer::singleShot(1000,run);}
bool obs_module_load(){obs_frontend_add_event_callback(event,nullptr);return true;}
void obs_module_unload(){obs_frontend_remove_event_callback(event,nullptr);}
