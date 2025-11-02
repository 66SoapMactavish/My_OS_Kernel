#include "philosopher.h"

int forks[PHI_NUM];
int eater;

void init() {
  for (int i = 0; i < PHI_NUM; ++i) {
    forks[i] = sem_open(1);
  }
  //eater = sem_open(PHI_NUM - 1);
}

void philosopher(int id) {
  while (1) {
    int left=id;
    int right=(id+1)%PHI_NUM;
    if(left<right){
      P(left);
      P(right);
    }else{
      P(right);
      P(left);
    }
    eat(id);
    V(right);
    V(left);
    think(id);
  }
}

