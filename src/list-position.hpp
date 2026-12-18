#pragma once
#include <QTreeWidget>
#include <QScrollBar>
namespace cue_list {
struct ListPosition {
 int offset, horizontal;
 QByteArray source;
 QString group;
 explicit ListPosition(QTreeWidget *tree)
  :offset(tree->verticalScrollBar()->value()),horizontal(tree->horizontalScrollBar()->value()){
  if(auto *row=tree->itemAt(1,0)){
   source=row->data(0,Qt::UserRole).toByteArray();
   if(source.isEmpty())group=row->text(0);
  }
 }
 void restore(QTreeWidget *tree)const{
  tree->doItemsLayout();
  int position=offset;
  if(offset>0)for(int i=0;i<tree->topLevelItemCount();++i){
   auto *row=tree->topLevelItem(i);
   const auto id=row->data(0,Qt::UserRole).toByteArray();
   if((!source.isEmpty()&&id==source)||(id.isEmpty()&&!group.isEmpty()&&row->text(0)==group)){
    position=i;break;
   }
  }
  tree->verticalScrollBar()->setValue(position);
  tree->horizontalScrollBar()->setValue(horizontal);
 }
};
}
