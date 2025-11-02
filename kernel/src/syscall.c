#include "klib.h"
#include "cte.h"
#include "sysnum.h"
#include "vme.h"
#include "serial.h"
#include "loader.h"
#include "proc.h"
#include "timer.h"
#include "file.h"
#include "network/arp.h"

typedef int (*syshandle_t)(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);

extern void *syscall_handle[NR_SYS];

void do_syscall(Context *ctx) {
  // TODO: WEEK2-interrupt call specific syscall handle and set ctx register
  int sysnum = ctx->eax;
  uint32_t arg1 = ctx->ebx;
  uint32_t arg2 = ctx->ecx;
  uint32_t arg3 = ctx->edx;
  uint32_t arg4 = ctx->esi;
  uint32_t arg5 = ctx->edi;
  int res;
  if (sysnum < 0 || sysnum >= NR_SYS) {
    res = -1;
  } else {
    res = ((syshandle_t)(syscall_handle[sysnum]))(arg1, arg2, arg3, arg4, arg5);
  }
  ctx->eax = res;
}

int sys_write(int fd, const void *buf, size_t count) {
  proc_t *proc = proc_curr()->group_leader;
  file_t *file = proc_getfile(proc, fd);
  if (file == NULL) {
    return -1;
  }
  return fwrite(file, buf, count);
}

int sys_read(int fd, void *buf, size_t count) {
  proc_t *proc = proc_curr()->group_leader;
  file_t *file = proc_getfile(proc, fd);
  if (file == NULL) {
    return -1;
  }
  return fread(file, buf, count);
}


int sys_brk(void *addr) {
  // TODO: WEEK3-virtual-memory
  proc_t * proc = proc_curr()->group_leader;// uncomment me in WEEK3-virtual-memory
  size_t brk = proc->brk; // rewrite me
  size_t new_brk = (size_t)PAGE_UP(addr); // rewrite me
  if (brk == 0) {
    proc_curr()->brk = new_brk; // uncomment me in WEEK3-virtual-memory
  } else if (new_brk > brk) {
    vm_map(proc->pgdir, brk, new_brk - brk, 7);
    proc->brk = new_brk;
  } else if (new_brk < brk) {
    // can just do nothing
    // recover memory, Lab 1 extend
    vm_unmap(proc->pgdir, new_brk, brk - new_brk);
    proc_curr()->brk = new_brk;
  }
  return 0;
}

void sys_sleep(int ticks) {
  // TODO(); // WEEK2-interrupt
  uint32_t beg_tick = get_tick();
  while(get_tick() - beg_tick <= ticks){
    //sti(); hlt(); cli(); // chage to me in WEEK2-interrupt
    proc_yield(); // change to me in WEEK4-process-api
    // thread_yield();
  }
  return;
}

int sys_exec(const char *path, char *const argv[]) {
  // TODO(); // WEEK2-interrupt, WEEK3-virtual-memory
  PD *pd_new = vm_alloc();
  proc_t *proc = proc_curr()->group_leader;
  assert(proc);
  if(load_user(pd_new, proc->ctx, path, argv) != 0){
    vm_teardown(pd_new);
    return -1;
  }
  PD *pd_old=proc->pgdir;
  proc->pgdir=pd_new;

  set_cr3(pd_new);
  set_tss(KSEL(SEG_KDATA), (uint32_t)proc->kstack + PGSIZE);
  vm_teardown(pd_old);

  //WEEK7-thread
  for (proc_t *thread = proc->thread_group; thread != NULL; thread = thread->thread_group) {
    thread_free(thread);
  }
  proc->thread_group = NULL;
  proc->thread_num = 1;
  proc_run(proc);


  // WEEK3-virtual-memory
  // DEFAULT
  printf("sys_exec is not implemented yet.");
  while(1);
}

int sys_getpid() {
  // WEEK3-virtual-memory
  return proc_curr()->tgid;
}

int sys_gettid() {
  //WEEK7-thread
  return proc_curr()->pid;
}

void sys_yield() {
  proc_yield();
}

int sys_fork() {
  // WEEK4-process-api
  proc_t* free=proc_alloc();
  if(free==NULL)return -1;
  proc_copycurr(free);
  proc_addready(free);
  return free->pid;
}

void sys_exit(int status) {
  // WEEK7-thread
  proc_t *proc = proc_curr();
  if (proc->tgid != proc->pid) {
    proc->group_leader->thread_num--;
     if (proc->detached==1) {
      for (proc_t *thread = proc->group_leader; thread != NULL; thread = thread->thread_group) {
        if (thread->thread_group == proc) {
          thread->thread_group = proc->thread_group;
          break;
        }
      }
      proc_set_kernel_parent(proc);
    }
    proc_makezombie(proc, status);
    INT(0x81);
    return;
  }else {
    while (proc->thread_num > 1) {
      proc_yield();
    }
    assert(proc->thread_num == 1);
    for (proc_t *thread = proc->thread_group; thread != NULL; thread = thread->thread_group) {
      thread_free(thread);
    }
    proc_makezombie(proc, status);
    INT(0x81);
  }

}

void sys_exit_group(int status) {
  // WEEK7-thread
  proc_t *proc = proc_curr();
  for (proc_t *thread = proc->thread_group; thread != NULL; thread = thread->thread_group) {
    thread_free(thread);
  }
  // WEEK4 process api
  proc_makezombie(proc_curr(),status);
  INT(0x81);
  assert(0);
}

int sys_wait(int *status) {
  // WEEK4 process api
  proc_t* current=proc_curr()->group_leader;
  if(current->child_num==0)return-1;
  
  sem_p(&current->zombie_sem);

  proc_t* zombie=proc_findzombie(current);
  while(zombie==NULL){
    proc_yield();
    zombie = proc_findzombie(current);
  }
  if(status!=NULL){
    *status = zombie->exit_code;
  }

  int pid=zombie->pid;
  proc_free(zombie);
  current->child_num--;
  return pid;
}

int sys_sem_open(int value) {
  // WEEK5-semaphore
  proc_t* proc=proc_curr()->group_leader;
  int key=proc_allocusem(proc);
  if(key==-1)return -1;

  usem_t* free=usem_alloc(value);
  if(free==NULL)return -1;

  proc->usems[key]=free;

  return key;
}

int sys_sem_p(int sem_id) {
  // WEEK5-semaphore
  proc_t* proc=proc_curr()->group_leader;
  usem_t* dest=proc_getusem(proc,sem_id);
  if(dest==NULL)return -1;

  sem_p(&dest->sem);
  return 0;
}

int sys_sem_v(int sem_id) {
  // WEEK5-semaphore
  proc_t* proc=proc_curr()->group_leader;
  usem_t* dest=proc_getusem(proc,sem_id);
  if(dest==NULL)return -1;

  sem_v(&dest->sem);
  return 0;
}

int sys_sem_close(int sem_id) {
  // WEEK5-semaphore

  proc_t* proc=proc_curr()->group_leader;
  usem_t* dest=proc_getusem(proc,sem_id);
  if(dest==NULL)return -1;

  usem_close(dest);
  proc->usems[sem_id]=NULL;
  return 0;
}

int sys_open(const char *path, int mode) {
  // Lab3-1
  proc_t *proc = proc_curr()->group_leader;
  int fd = proc_allocfile(proc);
  if (fd < 0) {
    return -1;
  }
  file_t *file = fopen(path, mode, 0);
  if (file == NULL) {
    return -1;
  }
  proc->files[fd] = file;
  return fd;
}

int sys_close(int fd) {
  // Lab3-1
  proc_t *proc = proc_curr()->group_leader;
  file_t *file = proc_getfile(proc, fd);
  if (file == NULL) {
    return -1;
  }
  fclose(file);
  proc->files[fd] = NULL;
  return 0;

}

int sys_dup(int fd) {
  // Lab3-1
  proc_t *proc = proc_curr()->group_leader;
  int new_fd = proc_allocfile(proc);
  if (new_fd < 0) {
    return -1;
  }
  file_t *file = proc_getfile(proc, fd);
  if (file == NULL) {
    return -1;
  }
  proc->files[new_fd] = file;
  fdup(file);
  return new_fd;
}

uint32_t sys_lseek(int fd, uint32_t off, int whence) {
  // Lab3-1
  proc_t *proc = proc_curr()->group_leader;
  file_t *file = proc_getfile(proc, fd);
  if (file == NULL) {
    return -1;
  }
  return fseek(file, off, whence);
}

int sys_fstat(int fd, struct stat *st) {
  proc_t *proc = proc_curr()->group_leader;
  file_t *file = proc_getfile(proc, fd);
  if (file == NULL) {
    return -1;
  }
  if (file->type == TYPE_FILE) {
    inode_t *inode = file->inode;
    st->type = itype(inode);
    st->size = isize(inode);
    st->node = ino(inode);
    return 0;
  } else if (file->type == TYPE_DEV) {
    st->type = TYPE_DEV;
    st->size = 0;
    st->node = 0;
    return 0;
  } else if (file->type == TYPE_PIPE) {
    st->type = TYPE_PIPE;
    st->size = file->pipe->full;
    st->node = 0;
    return 0;
  } if (file->type == TYPE_FIFO){
    st->type = TYPE_FIFO;
    st->size = file->pipe->full;
    st->node = 0;
    return 0;
  } else {
    return -1;
  }
}


int sys_chdir(const char *path) {
  // Lab3-2
  proc_t *proc = proc_curr()->group_leader;
  inode_t *inode = iopen(path, TYPE_NONE);
  if (inode == NULL) {
    return -1;
  }
  if (itype(inode) != TYPE_DIR) {
    iclose(inode);
    return -1;
  }
  if (proc->cwd) {
    iclose(proc->cwd);
  }
  proc->cwd = inode;
  return 0;

}

int sys_unlink(const char *path) {
  return iremove(path);
}

// optional syscall

void *sys_mmap() {
  for (size_t cur = USR_MEM; cur < VIR_MEM; cur += PGSIZE) {
    PTE *pte = vm_walkpte(proc_curr()->pgdir, cur, 0);
    if (pte == NULL || !(pte->val & PTE_P)) {
      vm_map(proc_curr()->pgdir, cur, PGSIZE, PTE_U | PTE_W | PTE_P);
      return (void*)cur;
    }
  }
  return NULL;
}

void sys_munmap(void *addr) {
  vm_unmap(proc_curr()->pgdir, (size_t)addr, PGSIZE);
}


int sys_clone(int (*entry)(void*), void *stack, void *arg, void (*ret_entry)(void)){
  proc_t *proc = proc_curr()->group_leader;
  proc_t *new_proc = proc_alloc();
  if (new_proc == NULL) {
    return -1;
  }
  // tgid
  new_proc->tgid = proc->tgid;
  // group_leader
  new_proc->group_leader = proc;
  // thread_group LinkedList
  new_proc->thread_group = proc->thread_group;
  proc->thread_group = new_proc;
  // parent
  new_proc->parent = NULL;
  // thread_num
  ++proc->thread_num;
  // page directory
  new_proc->pgdir = proc->pgdir;
  // maintain kstack
  uint32_t *stack_top = (uint32_t*)stack;
  *--stack_top = (uint32_t)arg;
  *--stack_top = (uint32_t)ret_entry; 
  // maintain context
  Context* ctx = new_proc->ctx;
  ctx->eip = (uint32_t)entry;
  ctx->esp = (uint32_t)stack_top;
  ctx->cs = USEL(SEG_UCODE);
  ctx->ds = USEL(SEG_UDATA);
  ctx->ss = USEL(SEG_UDATA);
  ctx->eflags = 0x202;
  proc_addready(new_proc);
  return new_proc->pid;
}


int sys_join(int tid, void **retval) {
  proc_t *caller = proc_curr();
  proc_t *target = pid2proc(tid);
  if(target==NULL||caller->pid==target->pid||target->joinable!=1)return 3;
  target->joinable=0;
  sem_p(&target->join_sem);
  if (retval) {
    *retval = (void*)target->exit_code;
  }
  return 0;

}

int sys_detach(int tid) {
  return thread_detach(tid);
}


int sys_kill(int pid, int signo) {
  proc_t *proc = pid2proc(pid);
  if (proc == NULL) {
    return 3;
  }
  if (!(signo >= 0 && signo < SIGNAL_NUM)) {
    return 22;
  }

  if (signo == SIGSTOP || signo == SIGCONT || signo == SIGKILL) {
    proc->sigaction[signo](signo, proc);
  }else{
    for (list_t *i = proc->sigpending_queue.next; i->ptr != NULL; i = i->next) {
      if ((int)i->ptr == signo) {
         return 0;
      }
    }
    list_enqueue(&proc->sigpending_queue, (void*)signo);
  }
  return 0;
}

int sys_cv_open() {
  return sys_sem_open(0);
}

int sys_cv_wait(int cv_id, int sem_id) {
  sys_sem_v(sem_id);
  sys_sem_p(cv_id);
  return 0;
}

int sys_cv_sig(int cv_id) {
  usem_t *usem = proc_getusem(proc_curr(), cv_id);
  if (usem == NULL) {
    return -1;
  }
  if (usem->sem.value < 0) {
    sem_v(&usem->sem);
    return 0;
  }
  return 0;
}

int sys_cv_sigall(int cv_id) {
  usem_t *usem = proc_getusem(proc_curr(), cv_id);
  if (usem == NULL) {
    return -1;
  }
  while (usem->sem.value < 0) {
    sem_v(&usem->sem);
  }
  return 0;
}

int sys_cv_close(int cv_id) {
  return sys_sem_close(cv_id);
}


int sys_pipe(int fd[2]) {
  file_t *pipe_files[2];
  int res = pipe_open(pipe_files);
  if (res < 0) {
    return -1;
  }
  proc_t *proc = proc_curr()->group_leader;
  int fd0 = proc_allocfile(proc);
  if (fd0 < 0) {
    return -1;
  }
  proc->files[fd0] = pipe_files[0];

  int fd1 = proc_allocfile(proc);
  if (fd1 < 0) {
    return -1;
  }
  proc->files[fd1] = pipe_files[1];
  fd[0] = fd0;
  fd[1] = fd1;
  return 0;
}


int sys_mkfifo(const char *path, int mode){
  if (!mkfifo(path, mode)) {
    return -1;
  }
  return 0;
}


int sys_link(const char *oldpath, const char *newpath) {
  return flink(oldpath, newpath);
}

int sys_symlink(const char *oldpath, const char *newpath) {
  return fsymlink(oldpath, newpath);
}

int sys_sigaction(int signo, const void *act, void **oldact){
  // WEEK8-signal: set new signal action handler
  proc_t *proc = proc_curr();
  if (signo < 0 || signo >= SIGNAL_NUM) {
    return -1;
  }
  if (oldact) {
    *oldact = proc->sigaction[signo];
  }
  proc->sigaction[signo] = act;
  return 0;
}
int sys_sigprocmask(int how, const int set, int *oldset){
  // WEEK8-signal: set new signal action handler
  proc_t *proc = proc_curr();
  if (oldset) {
    *oldset = proc->sigblocked;
  }
  if (how == SIG_BLOCK) {
    proc->sigblocked |= set;
  } else if (how == SIG_UNBLOCK) {
    proc->sigblocked &= ~set;
  } else if (how == SIG_SETMASK) {
    proc->sigblocked = set;
  }
  return 0;
}

int sys_arp_create(char *interface, char *ipAddr, char *arpResp, size_t size){
  // TODO(); // WEEK12-network
  assert(ipAddr);
  if(send_arpRequest(interface, ipAddr, arpResp) < 0) return -1;

  return 0;
}

int sys_arp_serve(char *interface){
  // TODO(); // WEEK12-network
  return recv_arpRequest(interface);
}

int sys_arp_receive(char *buff, size_t size){
  // TODO(); // WEEK12-network
  int return_size = e1000_receive(buff, size);
  if(return_size == 0) return -1;
  return return_size;
}



void *syscall_handle[NR_SYS] = {
  [SYS_write] = sys_write,
  [SYS_read] = sys_read,
  [SYS_brk] = sys_brk,
  [SYS_sleep] = sys_sleep,
  [SYS_exec] = sys_exec,
  [SYS_getpid] = sys_getpid,
  [SYS_gettid] = sys_gettid,
  [SYS_yield] = sys_yield,
  [SYS_fork] = sys_fork,
  [SYS_exit] = sys_exit,
  [SYS_exit_group] = sys_exit_group,
  [SYS_wait] = sys_wait,
  [SYS_sem_open] = sys_sem_open,
  [SYS_sem_p] = sys_sem_p,
  [SYS_sem_v] = sys_sem_v,
  [SYS_sem_close] = sys_sem_close,
  [SYS_open] = sys_open,
  [SYS_close] = sys_close,
  [SYS_dup] = sys_dup,
  [SYS_lseek] = sys_lseek,
  [SYS_fstat] = sys_fstat,
  [SYS_chdir] = sys_chdir,
  [SYS_unlink] = sys_unlink,
  [SYS_mmap] = sys_mmap,
  [SYS_munmap] = sys_munmap,
  [SYS_clone] = sys_clone,
  [SYS_join] = sys_join,
  [SYS_detach] = sys_detach,
  [SYS_kill] = sys_kill,
  [SYS_cv_open] = sys_cv_open,
  [SYS_cv_wait] = sys_cv_wait,
  [SYS_cv_sig] = sys_cv_sig,
  [SYS_cv_sigall] = sys_cv_sigall,
  [SYS_cv_close] = sys_cv_close,
  [SYS_pipe] = sys_pipe,
  [SYS_mkfifo] = sys_mkfifo,
  [SYS_link] = sys_link,
  [SYS_symlink] = sys_symlink,
  [SYS_sigaction] = sys_sigaction,
  [SYS_sigprocmask] = sys_sigprocmask,
  [SYS_arp_create] = sys_arp_create, 
  [SYS_arp_serve] = sys_arp_serve,
  [SYS_arp_receive] = sys_arp_receive,
  // [SYS_spinlock_open] = sys_spinlock_open,
  // [SYS_spinlock_acquire] = sys_spinlock_acquire,
  // [SYS_spinlock_release] = sys_spinlock_release,
  // [SYS_spinlock_close] = sys_spinlock_close,
};
