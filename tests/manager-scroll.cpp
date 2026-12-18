#include "../src/list-position.hpp"
#include <QApplication>
int main(int argc,char **argv){
 QApplication app(argc,argv);
 QTreeWidget tree;
 tree.setVerticalScrollMode(QAbstractItemView::ScrollPerItem);
 tree.setRootIsDecorated(false);
 tree.setUniformRowHeights(true);
 tree.resize(360,170);
 tree.show();
 auto fill=[&](int first,int end){
  tree.clear();
  for(int i=first;i<end;i++){
   auto *row=new QTreeWidgetItem(&tree,{QString::number(i)});
   row->setData(0,Qt::UserRole,QByteArray::number(i));
  }
  tree.setCurrentItem(tree.topLevelItem(0));
 };
 for(int size:{40,100,300,500}){
  fill(0,size);app.processEvents();
  tree.verticalScrollBar()->setValue(size-15);
  for(int n=0;n<10;n++){
   cue_list::ListPosition pos(&tree);
   fill(-n,size);
   pos.restore(&tree);app.processEvents();
   auto *row=tree.itemAt(1,0);
   if(!row||row->text(0).toInt()!=size-15)return 1;
  }
  cue_list::ListPosition pos(&tree);
  fill(0,2);pos.restore(&tree);app.processEvents();
  if(tree.verticalScrollBar()->value()!=0)return 2;
 }
 return 0;
}
