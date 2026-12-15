#include "manager-media.hpp"
#include <cstdio>
int main(int argc,char **argv){
 if(argc<2)return 2;
 int fails=0;
 for(int i=1;i<argc;++i){
  const QString path=QString::fromLocal8Bit(argv[i]+1);
  const auto files=cue_list::inspect({path},{});
  const bool hidden=cue_list::audioExtension(path)||files.value(path).audio;
  bool ok=files.value(path).size>0&&hidden==(argv[i][0]=='-');
  printf("%s %s\n",ok?"PASS":"FAIL",argv[i]);fails+=!ok;
 }
 return fails;
}
