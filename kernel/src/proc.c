#include "klib.h"
#include "cte.h"
#include "proc.h"

#define PROC_NUM 64

static __attribute__((used)) int next_pid = 1;

proc_t pcb[PROC_NUM];
static proc_t *curr = &pcb[0];

void init_proc() {
  // WEEK1: init proc status
  pcb[0].status = RUNNING;
  // WEEK2: add ctx and kstack for interruption
  pcb[0].kstack = (void *)(KER_MEM - PGSIZE);
  pcb[0].ctx = &pcb[0].kstack->ctx;
  // WEEK3: add pgdir
  pcb[0].pgdir = vm_curr();
  // WEEK5: semaphore
  sem_init(&pcb[0].zombie_sem, 0);
  // WEEK7: thread
  pcb[0].tgid = 1;
  pcb[0].thread_num = 1;
  pcb[0].group_leader = &pcb[0];
  pcb[0].thread_group = NULL;
  // WEEK7-thread: join & detach
  pcb[0].joinable = 1;
  pcb[0].detached = 0;
  sem_init(&pcb[0].join_sem, 0);

  // WEEK8-signal
  pcb[0].sigblocked = 0;
  for (int i = 0; i < SIGNAL_NUM; i++) {
    pcb[0].sigaction[i] = handle_signal;
  }
  list_init(&pcb[0].sigpending_queue);
  // Lab3-2: cwd
  pcb[0].cwd = iopen("/", TYPE_NONE);
}

proc_t *proc_alloc() {
  // WEEK1: alloc a new proc, find a unused pcb from pcb[1..PROC_NUM-1], return NULL if no such one
  for(int i=1;i<PROC_NUM;i++){
    if(pcb[i].status==UNUSED){
        pcb[i].pid=next_pid;
        next_pid=(next_pid%32767)+1;
        pcb[i].status=UNINIT;

        pcb[i].pgdir = vm_alloc();
        pcb[i].kstack = (kstack_t *)kalloc();
        pcb[i].ctx = &pcb[i].kstack->ctx;
        pcb[i].parent=NULL;
        pcb[i].child_num=0;

        sem_init(&pcb[i].zombie_sem, 0);
        for (int j = 0; j < MAX_USEM; j++)
        {
          pcb[i].usems[j]=NULL;
        }
        // thread
        pcb[i].tgid = pcb[i].pid;
        pcb[i].thread_num = 1;
        pcb[i].group_leader = &pcb[i];
        pcb[i].thread_group = NULL;
        // join & detach
        pcb[i].joinable = 1;
        pcb[i].detached = 0;
        sem_init(&pcb[i].join_sem, 0);
        // signal
        pcb[i].sigblocked = 0;
        for (int k = 0; k < SIGNAL_NUM; k++) {
          pcb[i].sigaction[k] = handle_signal;
        }
        list_init(&pcb[i].sigpending_queue);

        // file
        for (int j = 0; j < MAX_UFILE; j++)
        {
          pcb[i].files[j]=NULL;
        }

        // cwd
        pcb[i].cwd = NULL;

        return &pcb[i];
    }
  }
  return NULL;
}

void proc_free(proc_t *proc) {
  // WEEK3-virtual-memory: free proc's pgdir and kstack and mark it UNUSED
  proc->status=UNUSED;
  vm_teardown(proc->pgdir);
  proc->pgdir=NULL;
  proc->kstack=NULL;
  proc->ctx=NULL;
  proc->pid=-1;
  proc->brk=0;
  //WEEK8-signal
  proc->sigblocked = 0;
  for (int i = 0; i < SIGNAL_NUM; i++) {
    proc->sigaction[i] = NULL;
  }

  
}

proc_t *proc_curr() {
  return curr;
}

void proc_run(proc_t *proc) {
  // WEEK3: virtual memory
  proc->status = RUNNING;
  curr = proc;
  set_cr3(proc->pgdir);
  set_tss(KSEL(SEG_KDATA), (uint32_t)STACK_TOP(proc->kstack));
  // WEEK8-signal
  do_signal(proc_curr());
  irq_iret(proc->ctx);
}



void proc_addready(proc_t *proc) {
  // WEEK4-process-api: mark proc READY
  proc->status=READY;
}

void proc_yield() {
  // WEEK4-process-api: mark curr proc READY, then int $0x81
  curr->status = READY;
  INT(0x81);
}

void proc_copycurr(proc_t *proc) {
  // WEEK4-process-api: copy curr proc
  proc_t *parent_proc = proc_curr()->group_leader;
  vm_copycurr(proc->pgdir);
  proc->brk=parent_proc->brk;
  //proc->ctx=curr->ctx;
  memcpy(&proc->kstack->ctx, &curr->kstack->ctx, sizeof(Context));
  proc->ctx->eax = 0;

  ++parent_proc->child_num;
  proc->parent = parent_proc; 

  // WEEK5-semaphore: dup opened usems
  for (int i = 0; i < MAX_USEM; i++)
  {
    proc->usems[i]=parent_proc->usems[i];
    if(proc->usems[i]!=NULL){
      proc->usems[i]=usem_dup(proc->usems[i]);
    }
  }
  // Lab3-1: dup opened files
  for(int i=0;i<MAX_UFILE;i++){
    proc->files[i]=parent_proc->files[i];
    if(proc->files[i]!=NULL){
      proc->files[i]=fdup(proc->files[i]);
    }
  }
  // Lab3-2: dup cwd
  proc->cwd = idup(parent_proc->cwd);
}

void proc_makezombie(proc_t *proc, int exitcode) {
  // WEEK4-process-api: mark proc ZOMBIE and record exitcode, set children's parent to NULL
  proc->status=ZOMBIE;
  proc->exit_code=exitcode;

  for(int i=0;i<MAX_USEM;i++){
    if(proc->usems[i] != NULL) {
      usem_close(proc->usems[i]);
      proc->usems[i] = NULL; // 防止重复释放
    }
  }

  for(int i=0;i<PROC_NUM;i++){
    if(pcb[i].parent==proc){
      pcb[i].parent=NULL;
      proc_set_kernel_parent(&pcb[i]);
    }
  }
  // WEEK5-semaphore: release parent's semaphore
  if(proc->parent!=NULL){
    sem_v(&proc->parent->zombie_sem);
  }
  // WEEK7-thread
  sem_v(&proc->join_sem);
  // Lab3-1: close opened files
  for(int i=0;i<MAX_UFILE;i++){
    if(proc->files[i]!=NULL){
      fclose(proc->files[i]);
      proc->files[i]=NULL;
    }
  }
  // Lab3-2: close cwd
  if (proc->cwd) {
    iclose(proc->cwd);
  }

}

proc_t *proc_findzombie(proc_t *proc) {
  // WEEK4-process-api: find a ZOMBIE whose parent is proc, return NULL if none
  for(int i=0;i<PROC_NUM;i++){
    if(pcb[i].status==ZOMBIE&&pcb[i].parent==proc){
      return &pcb[i];
    }
  }
  return NULL;
}

void proc_block() {
  // WEEK4-process-api: mark curr proc BLOCKED, then int $0x81
  curr->status = BLOCKED;
  INT(0x81);
}

int proc_allocusem(proc_t *proc) {
  // WEEK5: find a free slot in proc->usems, return its index, or -1 if none
  proc = proc->group_leader;
  for(int i=0;i<MAX_USEM;i++){
    if(proc->usems[i]==NULL)return i;
  }
  return -1;
}

usem_t *proc_getusem(proc_t *proc, int sem_id) {
  // WEEK5: return proc->usems[sem_id], or NULL if sem_id out of bound
  proc = proc->group_leader;
  if(sem_id>=MAX_USEM)return NULL;
  return proc->usems[sem_id];
}

int proc_allocfile(proc_t *proc) {
  // Lab3-1: find a free slot in proc->files, return its index, or -1 if none
  for(int i=0;i<MAX_UFILE;i++){
    if(proc->files[i]==NULL)return i;
  }
  return -1;
}

file_t *proc_getfile(proc_t *proc, int fd) {
  // Lab3-1: return proc->files[fd], or NULL if fd out of bound
  if(fd>=MAX_UFILE)return NULL;
  return proc->files[fd];
}

void schedule(Context *ctx) {
  // WEEK4-process-api: save ctx to curr->ctx, then find a READY proc and run it
  curr->ctx=ctx;
  proc_t *target;
  int current=curr-pcb;
  int next=current+1;
  while(current!=next){
    if(pcb[next].status==READY){
      target=&pcb[next];
      break;
    }
    next=(next+1)%PROC_NUM;
  } 
  if(current==next){
    target=&pcb[next];
  }
  proc_run(target);
}

// WEEK7-thread
void thread_free(proc_t *thread) {
  thread->status = UNUSED;
  thread->pgdir = NULL;
  thread->kstack = NULL;
  thread->ctx = NULL;
  thread->pid = -1;
  thread->brk = 0;

  // WEEK8-signal
  thread->sigblocked = 0;
  for (int i = 0; i < SIGNAL_NUM; i++) {
    thread->sigaction[i] = NULL;
  }

}

int thread_detach(int tid) {
  for (int i=0;i<PROC_NUM;i++) {
    if (pcb[i].pid == tid) {
      pcb[i].detached = 1;
      pcb[i].joinable = 0;
      return 0;
    }
  }
  return -1;
}

void proc_set_kernel_parent(proc_t *proc) {
  proc->parent = pcb;
  pcb->child_num++;
}

proc_t *pid2proc(int pid) {
  for (int i=0;i<PROC_NUM;i++) {
    if (pcb[i].pid == pid) {
      return &pcb[i];
    }
  }
  return NULL;
}

// WEEK8-signal
void do_signal(proc_t *proc) {
  for (list_t *i = proc->sigpending_queue.next; i->ptr != NULL; i = i->next) {
    int signo = (int)i->ptr;
    if (proc->sigblocked >> signo & 1) {
      continue;
    }
    proc->sigaction[signo](signo, proc);
    list_remove(&proc->sigpending_queue, i);
    return;
  }
}

void handle_signal(int signo, proc_t *proc) {
  // WEEK8-signal
  assert(signo >= 0 && signo < SIGNAL_NUM);
  switch (signo) {
    case SIGSTOP:
      // Handle SIGHUP logic
      proc->status = BLOCKED;
      if (proc == curr) {
        INT(0x81);
      }
      break;

    case SIGCONT:
      // TODO: Implement SIGCONT logic here
      proc->status = READY;
      break;

    case SIGKILL:
      // Handle SIGKILL signal
      for (proc_t *thread = proc->thread_group; thread != NULL; thread = thread->thread_group) {
        thread_free(thread);
      }
      proc_makezombie(proc, 9);
      if (proc->pid == proc_curr()->pid) {
        INT(0x81);
      }
      break;

    case SIGUSR1:
      printf("Signal SIGUSR1 in proc %d is not defined.\n", proc_curr()->tgid);
      break;

    case SIGUSR2:
      printf("Signal SIGUSR2 in proc %d is not defined.\n", proc_curr()->tgid);
      break;

    default:
      printf("Received an invalid signal number: %d\n", signo);
      panic("Signal error");
      break;
  }
}
