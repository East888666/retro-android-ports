/* SPDX-License-Identifier: Apache-2.0 */
/* Real mediaserver, default discard HAL; no physical media devices. */
#include <grp.h>
#include <sys/resource.h>

static int fw_media_prepare(void)
{
    const char *nodes[]={"binder","ashmem","null","zero","random","urandom","__properties__"};
    char saved[PATH_MAX],from[PATH_MAX],to[PATH_MAX];
    struct stat st,kmsg;unsigned i;int fd,cap;FILE *pattern;char value[PROP_VALUE_MAX];
    struct rlimit limit={64*1024*1024,64*1024*1024};
    pattern=fopen("/proc/sys/kernel/core_pattern","r");if(!pattern)return -1;
    if(!fgets(value,sizeof(value),pattern)||strcmp(value,"core\n")){fclose(pattern);return -1;}fclose(pattern);
    if(__system_property_get("ro.test_harness",value)>0&&!strcmp(value,"1"))return -1;
    if(stat("/dev/kmsg",&kmsg)||!S_ISCHR(kmsg.st_mode))return -1;
    snprintf(to,sizeof(to),"%s/media-core",fw_root);
    if(mkdir(to,0700)||chown(to,1013,1013)||chdir(to)||setrlimit(RLIMIT_CORE,&limit))return -1;
    /* These alternate HAL/config search paths must stay absent. */
    if(!lstat("/vendor/lib/hw",&st)||errno!=ENOENT||
            !lstat("/vendor/etc",&st)||errno!=ENOENT)return -1;
    if(syscall(__NR_unshare,CLONE_NEWNS)||mount(NULL,"/",NULL,MS_REC|MS_PRIVATE,NULL))return -1;
    snprintf(saved,sizeof(saved),"%s/media-dev",fw_root);
    if(mkdir(saved,0700)||mount("tmpfs",saved,"tmpfs",MS_NOSUID|MS_NOEXEC,"mode=0755"))return -1;
    for(i=0;i<sizeof(nodes)/sizeof(nodes[0]);i++) {
        snprintf(from,sizeof(from),"/dev/%s",nodes[i]);
        snprintf(to,sizeof(to),"%s/%s",saved,nodes[i]);
        fd=open(to,O_CREAT|O_EXCL|O_WRONLY|O_CLOEXEC,0600);if(fd<0)return -1;close(fd);
        if(mount(from,to,NULL,MS_BIND,NULL))return -1;
        if(!strcmp(nodes[i],"__properties__")&&
                mount(NULL,to,NULL,MS_BIND|MS_REMOUNT|MS_RDONLY,NULL))return -1;
    }
    snprintf(to,sizeof(to),"%s/socket",saved);
    if(mkdir(to,0755)||mount("/dev/socket",to,NULL,MS_BIND,NULL))return -1;
    /* A new private device inode permits ordinary media logging without
     * changing the existing root-only global node. A regular-file kmsg
     * substitute corrupts logs when independent opens overwrite offsets. */
    snprintf(to,sizeof(to),"%s/kmsg",saved);
    if(mknod(to,S_IFCHR|0200,kmsg.st_rdev)||chown(to,1013,1013)||
            mount(saved,"/dev",NULL,MS_BIND|MS_REC,NULL)||
            umount2(saved,MNT_DETACH))return -1;
    snprintf(from,sizeof(from),"%s/media-hw",fw_root);
    if(mount(from,"/system/lib/hw",NULL,MS_BIND,NULL)||
            mount(NULL,"/system/lib/hw",NULL,MS_BIND|MS_REMOUNT|MS_RDONLY,NULL))return -1;
    snprintf(from,sizeof(from),"%s/media-etc",fw_root);
    if(mount(from,"/system/etc",NULL,MS_BIND,NULL)||
            mount(NULL,"/system/etc",NULL,MS_BIND|MS_REMOUNT|MS_RDONLY,NULL)||
            net_copy("/proc/self/mountinfo","media-mounts.txt"))return -1;
    for(cap=0;cap<64;cap++) {
        int present=prctl(PR_CAPBSET_READ,cap);
        if(present<0){if(errno==EINVAL)break;return -1;}
        if(prctl(PR_CAPBSET_DROP,cap)||prctl(PR_CAPBSET_READ,cap)!=0)return -1;
    }
    if(prctl(PR_SET_NO_NEW_PRIVS,1,0,0,0)||setgroups(0,NULL)||setgid(1013)||setuid(1013)||
            getuid()!=1013||geteuid()!=1013||getgid()!=1013||getegid()!=1013)return -1;
    /* Credential changes clear the earlier PDEATHSIG setting. */
    if(prctl(PR_SET_PDEATHSIG,SIGKILL)||getppid()==1)return -1;
    {struct __user_cap_header_struct h;struct __user_cap_data_struct d[2];
     memset(&h,0,sizeof(h));h.version=_LINUX_CAPABILITY_VERSION_3;
     if(syscall(__NR_capget,&h,d)||d[0].effective||d[1].effective||d[0].permitted||d[1].permitted||
             d[0].inheritable||d[1].inheritable)return -1;}
    {DIR *dir=opendir("/dev");struct dirent *e;unsigned count=0;
     if(!dir)return -1;
     while((e=readdir(dir))) {
         int known=0;
         if(!strcmp(e->d_name,".")||!strcmp(e->d_name,".."))continue;
         for(i=0;i<sizeof(nodes)/sizeof(nodes[0]);i++)if(!strcmp(e->d_name,nodes[i]))known=1;
         if(!strcmp(e->d_name,"socket")||!strcmp(e->d_name,"kmsg"))known=1;
         if(!known){closedir(dir);return -1;}
         snprintf(to,sizeof(to),"/dev/%s",e->d_name);
         if(lstat(to,&st)){closedir(dir);return -1;}
         printf("MEDIA_DEVICE name=%s type=%s rdev=%lu uid=%u gid=%u mode=%o\n",e->d_name,
                S_ISCHR(st.st_mode)?"char":S_ISREG(st.st_mode)?"file":S_ISDIR(st.st_mode)?"dir":"other",
                (unsigned long)st.st_rdev,(unsigned)st.st_uid,(unsigned)st.st_gid,(unsigned)(st.st_mode&07777));count++;
     }
     closedir(dir);if(count!=9)return -1;}
    printf("PASS media guards: uid=1013 groups=none caps=0 no_new_privs=1; private device whitelist + default audio HAL/config only\n");
    return 0;
}

static int fw_software_fds(pid_t pid,const char *name,const char *label)
{
    const char *allowed[]={"/dev/binder","/dev/ashmem","/dev/null","/dev/zero","/dev/random","/dev/urandom","/dev/kmsg"};
    dev_t devices[7];DIR *dir;struct dirent *e;struct stat st;
    char path[PATH_MAX],target[PATH_MAX];FILE *out;unsigned i;int bad=0;
    for(i=0;i<7;i++){if(stat(allowed[i],&st)||!S_ISCHR(st.st_mode))return -1;devices[i]=st.st_rdev;}
    snprintf(path,sizeof(path),"/proc/%ld/fd",(long)pid);dir=opendir(path);if(!dir)return -1;
    snprintf(path,sizeof(path),"%s/%s-fds.txt",fw_root,name);out=fopen(path,"wx");
    if(!out){closedir(dir);return -1;}
    while((e=readdir(dir))) {
        ssize_t n;int known=0;
        if(e->d_name[0]=='.')continue;
        snprintf(path,sizeof(path),"/proc/%ld/fd/%s",(long)pid,e->d_name);
        if(stat(path,&st)){if(errno==ENOENT)continue;bad=1;break;}
        n=readlink(path,target,sizeof(target)-1);if(n<0){if(errno==ENOENT)continue;bad=1;break;}target[n]=0;
        fprintf(out,"fd=%s type=%s rdev=%lu target=%s\n",e->d_name,S_ISCHR(st.st_mode)?"char":S_ISBLK(st.st_mode)?"block":"other",(unsigned long)st.st_rdev,target);
        if(S_ISBLK(st.st_mode)){bad=1;break;}
        if(S_ISCHR(st.st_mode)) {
            for(i=0;i<7;i++)if(st.st_rdev==devices[i])known=1;
            if(!known){bad=1;break;}
        }
    }
    closedir(dir);if(fclose(out))bad=1;
    if(!bad)printf("PASS %s FD audit: no block or non-whitelisted character devices\n",label);
    return bad?-1:0;
}
