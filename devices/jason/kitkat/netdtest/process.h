/* SPDX-License-Identifier: Apache-2.0 */
#ifndef JASON_NET_PROCESS_H
#define JASON_NET_PROCESS_H
static pid_t net_launch_guarded(char *const args[],const char *log,int own_group,int (*guard)(void))
{
    pid_t p=fork();
    if(p==0) {
        char path[PATH_MAX],libs[PATH_MAX];int fd;
        if(prctl(PR_SET_PDEATHSIG,SIGKILL)||(own_group&&setpgid(0,0)))_exit(126);
        snprintf(path,sizeof(path),"%s/%s",net_root,log);
        fd=open(path,O_WRONLY|O_CREAT|O_EXCL,0600);if(fd<0)_exit(126);
        dup2(fd,1);dup2(fd,2);close(fd);
        snprintf(libs,sizeof(libs),"%s/lib:/system/lib",net_root);
        if(setenv("LD_LIBRARY_PATH",libs,1))_exit(126);
        if(guard&&guard()){perror("FAIL restricted daemon capabilities");_exit(126);}
        execv(args[0],args);perror("FAIL exec native candidate");_exit(127);
    }
    return p;
}

static inline pid_t net_launch(char *const args[],const char *log,int own_group)
{
    return net_launch_guarded(args,log,own_group,NULL);
}

static int net_wait(pid_t *pid,unsigned ms)
{
    int status;int64_t deadline=now_ms()+ms;
    while(!interrupted&&now_ms()<deadline) {
        pid_t r=waitpid(*pid,&status,WNOHANG);
        if(r==*pid){*pid=-1;return WIFEXITED(status)&&!WEXITSTATUS(status)?0:-1;}
        if(r<0&&errno!=EINTR)return -1;
        usleep(50000);
    }
    return -1;
}

static int net_has(const char *name,const char *needle)
{
    char path[PATH_MAX],buf[8192];int fd;ssize_t n;
    snprintf(path,sizeof(path),"%s/%s",net_root,name);
    fd=open(path,O_RDONLY|O_CLOEXEC);if(fd<0)return 0;
    n=read(fd,buf,sizeof(buf)-1);close(fd);if(n<0)return 0;buf[n]=0;
    return strstr(buf,needle)!=NULL;
}

static int net_reap_named(const char *name)
{
    int round,status;
    for(round=0;round<40;round++) {
        DIR *d=opendir("/proc");struct dirent *e;int found=0;if(!d)return -1;
        while((e=readdir(d))) {
            char *end,*tail,path[96],buf[4096];long pid=strtol(e->d_name,&end,10),ppid;FILE *f;
            if(*end||pid<=0||pid==getpid())continue;
            snprintf(path,sizeof(path),"/proc/%ld/stat",pid);f=fopen(path,"r");if(!f)continue;
            tail=fgets(buf,sizeof(buf),f);fclose(f);
            if(!tail||(tail=strrchr(buf,')'))==NULL||sscanf(tail+1," %*c %ld",&ppid)!=1||ppid!=getpid())continue;
            found++;kill((pid_t)pid,round<5?SIGTERM:SIGKILL);
        }
        closedir(d);while(waitpid(-1,&status,WNOHANG)>0){}
        if(!found){printf("PASS %s owned descendants reaped\n",name);return 0;}
        usleep(100000);
    }
    return -1;
}

static inline int net_reap(void) { return net_reap_named("netd"); }
#endif
