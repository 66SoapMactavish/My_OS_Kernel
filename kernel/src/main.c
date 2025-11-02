#include "klib.h"
#include "serial.h"
#include "vme.h"
#include "cte.h"
#include "loader.h"
#include "fs.h"
#include "proc.h"
#include "timer.h"
#include "dev.h"
#include "pci.h"

void init_user_and_go();

int main() {
  init_gdt();
  init_serial();
  init_fs();
  init_page(); // uncomment me at WEEK3-virtual-memory
  init_cte(); // uncomment me at WEEK2-interrupt
  init_timer(); // uncomment me at WEEK2-interrupt
  init_proc(); // uncomment me at WEEK1-os-start
  init_dev(); // uncomment me at Lab3-1
  init_pci(); // uncomment me at Lab3-2
  printf("Hello from OS!\n");
  init_user_and_go();
  panic("should never come back");
}

void init_user_and_go() {
  proc_t *proc = proc_alloc();
  assert(proc);
  proc->cwd = iopen("/", TYPE_NONE);
  char *argv[] = {"sh",NULL};
  assert(load_user(proc->pgdir, proc->ctx, "sh", argv) == 0);
  proc_addready(proc);
  sti();
  // WEEK7-thread: kernel free all isolated processes or detached threads
  proc_t *kernel = proc_curr();
  // infinit loop
  while(1){
    proc_t *proc_child; 
    // Don't use zombie_sem cause there should always be one process being runnable.
    cli(); // close interrupt first
    while(!(proc_child=proc_findzombie(kernel))){
      sti();
      proc_yield();
    } 
    if (proc_child->tgid == proc_child->pid) {
      proc_free(proc_child);
    } else {
      thread_free(proc_child);
    }
    kernel->child_num--;
  }

}

 