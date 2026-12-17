/* SPDX-License-Identifier: Apache-2.0 */
/* Unmodified KitKat keystore; software HAL and fresh per-run tmpfs cwd. */
static int fw_keystore_prepare(void)
{
    const char *nodes[]={"binder","ashmem","null","zero","random","urandom","__properties__"};
    char saved[PATH_MAX],from[PATH_MAX],to[PATH_MAX];
    struct stat st,kmsg;unsigned i;int fd,cap;
    struct rlimit limit={0,0};
    if(stat("/dev/kmsg",&kmsg)||!S_ISCHR(kmsg.st_mode)||setrlimit(RLIMIT_CORE,&limit))return -1;
    if(!lstat("/vendor/lib/hw",&st)||errno!=ENOENT)return -1;
    if(syscall(__NR_unshare,CLONE_NEWNS)||mount(NULL,"/",NULL,MS_REC|MS_PRIVATE,NULL))return -1;
    snprintf(saved,sizeof(saved),"%s/keystore-dev",fw_root);
    if(mkdir(saved,0700)||mount("tmpfs",saved,"tmpfs",MS_NOSUID|MS_NOEXEC,"mode=0755"))return -1;
    for(i=0;i<sizeof(nodes)/sizeof(nodes[0]);i++) {
        snprintf(from,sizeof(from),"/dev/%s",nodes[i]);
        snprintf(to,sizeof(to),"%s/%s",saved,nodes[i]);
        fd=open(to,O_CREAT|O_EXCL|O_WRONLY|O_CLOEXEC,0600);if(fd<0)return -1;close(fd);
        if(mount(from,to,NULL,MS_BIND,NULL))return -1;
        if(!strcmp(nodes[i],"__properties__")&&
                mount(NULL,to,NULL,MS_BIND|MS_REMOUNT|MS_RDONLY,NULL))return -1;
    }
    snprintf(to,sizeof(to),"%s/kmsg",saved);
    if(mknod(to,S_IFCHR|0200,kmsg.st_rdev)||chown(to,1017,1017)||
            mount(saved,"/dev",NULL,MS_BIND|MS_REC,NULL)||umount2(saved,MNT_DETACH))return -1;
    snprintf(from,sizeof(from),"%s/keystore-hw",fw_root);
    if(mount(from,"/system/lib/hw",NULL,MS_BIND,NULL)||
            mount(NULL,"/system/lib/hw",NULL,MS_BIND|MS_REMOUNT|MS_RDONLY,NULL))return -1;
    for(cap=0;cap<64;cap++) {
        int present=prctl(PR_CAPBSET_READ,cap);
        if(present<0){if(errno==EINVAL)break;return -1;}
        if(prctl(PR_CAPBSET_DROP,cap)||prctl(PR_CAPBSET_READ,cap)!=0)return -1;
    }
    if(prctl(PR_SET_NO_NEW_PRIVS,1,0,0,0)||setgroups(0,NULL)||setgid(1017)||setuid(1017)||
            getuid()!=1017||geteuid()!=1017||getgid()!=1017||getegid()!=1017)return -1;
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
         if(!strcmp(e->d_name,"kmsg"))known=1;
         if(!known){closedir(dir);return -1;}
         snprintf(to,sizeof(to),"/dev/%s",e->d_name);
         if(lstat(to,&st)){closedir(dir);return -1;}
         printf("KEYSTORE_DEVICE name=%s type=%s rdev=%lu uid=%u gid=%u mode=%o\n",e->d_name,
                S_ISCHR(st.st_mode)?"char":S_ISREG(st.st_mode)?"file":"other",
                (unsigned long)st.st_rdev,(unsigned)st.st_uid,(unsigned)st.st_gid,(unsigned)(st.st_mode&07777));count++;
     }
     closedir(dir);if(count!=8)return -1;}
    printf("PASS keystore guards: uid=1017 groups=none caps=0 no_new_privs=1; private device whitelist + software HAL only\n");
    return 0;
}

/* Stock reset skips dotfiles: only .metadata and user_0/.masterkey remain.
 * The entire private tmpfs is discarded after terminating keystore. */
static int fw_keystore_storage(void)
{
    char path[PATH_MAX],entry[PATH_MAX];DIR *dir,*user;struct dirent *e,*u;struct stat st;
    int metadata=0,masterkey=0;FILE *out;
    snprintf(path,sizeof(path),"%s/keystore-data",fw_root);dir=opendir(path);if(!dir)return -1;
    snprintf(entry,sizeof(entry),"%s/keystore-storage.txt",fw_root);out=fopen(entry,"wx");
    if(!out){closedir(dir);return -1;}
    while((e=readdir(dir))) {
        if(!strcmp(e->d_name,".")||!strcmp(e->d_name,".."))continue;
        snprintf(entry,sizeof(entry),"%s/%s",path,e->d_name);
        if(lstat(entry,&st)||st.st_uid!=1017||st.st_gid!=1017)goto fail;
        if(!strcmp(e->d_name,".metadata")&&S_ISREG(st.st_mode)&&st.st_size==4)metadata=1;
        else if(!strcmp(e->d_name,"user_0")&&S_ISDIR(st.st_mode)&&(st.st_mode&07777)==0700) {
            user=opendir(entry);if(!user)goto fail;
            while((u=readdir(user))) {
                if(!strcmp(u->d_name,".")||!strcmp(u->d_name,".."))continue;
                if(strcmp(u->d_name,".masterkey")){fprintf(stderr,"FAIL keystore unexpected residual %s\n",u->d_name);closedir(user);goto fail;}
                snprintf(entry,sizeof(entry),"%s/user_0/.masterkey",path);
                {struct stat key;
                 if(lstat(entry,&key)||!S_ISREG(key.st_mode)||key.st_uid!=1017||key.st_gid!=1017||
                         (key.st_mode&07777)!=0600||key.st_nlink!=1||key.st_size<=0||key.st_size>1024){closedir(user);goto fail;}
                 fprintf(out,"name=user_0/.masterkey uid=1017 gid=1017 mode=600 bytes=%lu\n",(unsigned long)key.st_size);masterkey=1;}
            }
            closedir(user);
        } else goto fail;
        fprintf(out,"name=%s uid=1017 gid=1017 mode=%o bytes=%lu\n",e->d_name,(unsigned)(st.st_mode&07777),(unsigned long)st.st_size);
    }
    closedir(dir);if(fclose(out)||!metadata||!masterkey)return -1;
    printf("PASS keystore tmpfs storage: metadata + user_0/.masterkey only; no probe aliases remain\n");return 0;
fail:
    closedir(dir);fclose(out);return -1;
}
