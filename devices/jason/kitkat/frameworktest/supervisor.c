/* SPDX-License-Identifier: Apache-2.0 */
/* Reuse the audited protocol/idle/namespace/owned-child primitives. */
#define main jason_binderprobe_main
#include "../bindertest/probe.c"
#undef main
#include <arpa/inet.h>
#include <stddef.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/klog.h>
#include <sys/statfs.h>
#include <sys/un.h>
#ifndef PR_SET_CHILD_SUBREAPER
#define PR_SET_CHILD_SUBREAPER 36
#endif

static char fw_root[PATH_MAX];
static int fw_cpu, fw_acct;
static int fw_cpu_bind, fw_acct_bind;
static int fw_cpu_group, fw_acct_group;
static char fw_group[64];
static int storage_drop_caps(void);
static int fw_media_prepare(void);
static int fw_keystore_prepare(void);

static int fw_dir(const char *path, mode_t mode, uid_t uid, gid_t gid)
{
    struct stat st;
    int created = mkdir(path, mode) == 0;
    int fd;
    if (!created && errno != EEXIST) return -1;
    fd = open(path, O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if (fd < 0) return -1;
    if ((created && (fchown(fd,uid,gid) || fchmod(fd,mode))) || fstat(fd,&st) ||
            !S_ISDIR(st.st_mode) || st.st_uid!=uid || st.st_gid!=gid || (st.st_mode&07777)!=mode) {
        close(fd); fprintf(stderr,"FAIL directory ownership/mode %s\n",path); return -1;
    }
    close(fd);
    printf("PREP %s mode=%o uid=%u gid=%u %s\n",path,mode,uid,gid,created?"created":"verified");
    return 0;
}

static int fw_prepare(void)
{
    struct statfs fs;
    const char *dirs[]={"dalvik-cache","resource-cache","system","app","app-private","app-lib","data","anr","media"};
    unsigned i, nodes=0; DIR *d; struct dirent *e;struct stat media;
    if (geteuid()!=0 || statfs("/data",&fs) || (unsigned long)fs.f_type!=0x01021994UL) {
        fprintf(stderr,"REFUSE preparation requires root and tmpfs /data\n"); return -1;
    }
    for(i=0;i<sizeof(dirs)/sizeof(dirs[0]);i++) {
        char path[128];snprintf(path,sizeof(path),"/data/%s",dirs[i]);
        /* installd's multi-user migration legitimately changes this one
         * directory. Preserve either exact known state; never reset it. */
        if(!strcmp(dirs[i],"media")&&
                (lstat(path,&media)||!(S_ISDIR(media.st_mode)&&media.st_uid==1000&&
                media.st_gid==1000&&(media.st_mode&07777)==0775))) {
            if(fw_dir(path,0770,1023,1023))return -1;
            continue;
        }
        if(fw_dir(path,(!strcmp(dirs[i],"system")||!strcmp(dirs[i],"anr")||!strcmp(dirs[i],"media"))?0775:0771,1000,1000))return -1;
    }
    if(fw_dir("/dev/cpuctl",0755,0,0)||fw_dir("/acct",0755,0,0))return -1;
    d=opendir("/dev/input");if(!d)return -1;
    while((e=readdir(d))) {
        char path[PATH_MAX];struct stat st;
        if(e->d_name[0]=='.')continue;
        snprintf(path,sizeof(path),"/dev/input/%s",e->d_name);
        if(lstat(path,&st)||!S_ISCHR(st.st_mode)||st.st_uid!=0) {closedir(d);return -1;}
        if((st.st_gid!=2000 && st.st_gid!=1004) ||
                ((st.st_mode&0777)!=0640 && (st.st_mode&0777)!=0660)) {closedir(d);return -1;}
        if(chown(path,0,1004)||chmod(path,0660)||lstat(path,&st)||st.st_gid!=1004||(st.st_mode&0777)!=0660) {closedir(d);return -1;}
        nodes++;
    }
    closedir(d);if(!nodes)return -1;
    printf("PASS preparation: tmpfs directories + %u input nodes root:input 0660; no service started\n",nodes);
    return 0;
}

static int fw_write(const char *path,const char *value,uid_t uid,gid_t gid,mode_t mode)
{
    int fd=open(path,O_WRONLY|O_CLOEXEC);size_t n=strlen(value);int bad;
    if(fd<0)return -1;
    bad=n && write(fd,value,n)!=(ssize_t)n;close(fd);
    return bad || chown(path,uid,gid) || chmod(path,mode) ? -1:0;
}

static int fw_cgroups(void)
{
    FILE *f=fopen("/proc/cgroups","r");char line[256],name[64];int hierarchy,count,enabled;
    int cpu=0,acct=0;
    if(!f)return -1;
    while(fgets(line,sizeof(line),f)) {
        if(sscanf(line,"%63s %d %d %d",name,&hierarchy,&count,&enabled)!=4)continue;
        if(!strcmp(name,"cpu")||!strcmp(name,"cpuacct")) {
            if(!enabled){fclose(f);fprintf(stderr,"REFUSE disabled cgroup controller %s\n",name);return -1;}
            printf("CGROUP controller=%s hierarchy=%d (private view, unique owned subtree)\n",name,hierarchy);
            if(!strcmp(name,"cpu"))cpu=1;else acct=1;
        }
    }
    fclose(f);if(!cpu||!acct)return -1;
    if(mount("none","/dev/cpuctl","cgroup",MS_NOSUID|MS_NODEV|MS_NOEXEC,"cpu"))return -1;
    fw_cpu=1;
    snprintf(fw_group,sizeof(fw_group),"jason-fw.%ld",(long)getpid());
    {char path[128];snprintf(path,sizeof(path),"/dev/cpuctl/%s",fw_group);
     if(mkdir(path,0755))return -1;fw_cpu_group=1;
     if(mount(path,"/dev/cpuctl",NULL,MS_BIND,NULL))return -1;fw_cpu_bind=1;}
    if(fw_dir("/dev/cpuctl/apps",0755,0,0)||fw_dir("/dev/cpuctl/apps/bg_non_interactive",0755,0,0))return -1;
    if(fw_write("/dev/cpuctl/apps/tasks","",1000,1000,0666)||
            fw_write("/dev/cpuctl/apps/bg_non_interactive/tasks","",1000,1000,0666)||
            fw_write("/dev/cpuctl/apps/cpu.shares","1024",0,0,0644)||
            fw_write("/dev/cpuctl/apps/bg_non_interactive/cpu.shares","52",0,0,0644))return -1;
    if(mount("none","/acct","cgroup",MS_NOSUID|MS_NODEV|MS_NOEXEC,"cpuacct"))return -1;
    fw_acct=1;
    {char path[128];snprintf(path,sizeof(path),"/acct/%s",fw_group);
     if(mkdir(path,0755))return -1;fw_acct_group=1;
     if(mount(path,"/acct",NULL,MS_BIND,NULL))return -1;fw_acct_bind=1;}
    if(fw_dir("/acct/uid",0755,0,0))return -1;
    printf("PASS private cpu/cpuacct mounts and foreground/background task permissions\n");
    return 0;
}

static int fw_save(pid_t pid,const char *leaf,const char *name)
{
    char from[128],to[PATH_MAX],buf[4096];ssize_t n;int in,out,bad=0;
    snprintf(from,sizeof(from),"/proc/%ld/%s",(long)pid,leaf);
    snprintf(to,sizeof(to),"%s/%s",fw_root,name);
    in=open(from,O_RDONLY|O_CLOEXEC);out=open(to,O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC,0600);
    if(in<0||out<0){if(in>=0)close(in);if(out>=0)close(out);return -1;}
    while((n=read(in,buf,sizeof(buf)))>0)if(write(out,buf,n)!=n){bad=1;break;}
    if(n<0)bad=1;close(in);if(close(out))bad=1;return bad?-1:0;
}

static pid_t fw_launch(char *const args[],const char *log,int socketfd,const char *socketname)
{
    pid_t p=fork();
    if(p==0) {
        char path[PATH_MAX],libs[PATH_MAX],jar[PATH_MAX],number[24],key[64];int fd;
        prctl(PR_SET_PDEATHSIG,SIGKILL);
        snprintf(path,sizeof(path),"%s/%s",fw_root,log);
        fd=open(path,O_WRONLY|O_CREAT|O_TRUNC,0600);if(fd<0)_exit(126);
        dup2(fd,1);dup2(fd,2);close(fd);
        snprintf(libs,sizeof(libs),"%s/lib:/system/lib",fw_root);
        snprintf(jar,sizeof(jar),"%s/probe.jar",fw_root);
        if(setenv("LD_LIBRARY_PATH",libs,1)||setenv("ANDROID_DATA","/data",1)||
                setenv("CLASSPATH",jar,1)||setenv("EXTERNAL_STORAGE","/data/media",1)||
                setenv("MEDIA_STORAGE","/data/media",1))_exit(126);
        unsetenv("EMULATED_STORAGE_SOURCE");unsetenv("EMULATED_STORAGE_TARGET");
        if(socketfd>=0){snprintf(number,sizeof(number),"%d",socketfd);snprintf(key,sizeof(key),"ANDROID_SOCKET_%s",socketname?socketname:"zygote");if(setenv(key,number,1))_exit(126);}
        else unsetenv("ANDROID_SOCKET_zygote");
        if(socketname&&!strcmp(socketname,"vold")&&storage_drop_caps())_exit(126);
        if(socketname&&(!strcmp(socketname,"media")||!strcmp(socketname,"keystore"))) {
            fd=open("/dev/null",O_RDONLY|O_CLOEXEC);
            if(fd<0||dup2(fd,0)<0)_exit(126);if(fd>2)close(fd);
            if(!strcmp(socketname,"media")?fw_media_prepare():fw_keystore_prepare()){perror("FAIL software service preparation");_exit(126);}
        }
        if(socketname&&!strcmp(socketname,"system-query")&&
                (setgroups(0,NULL)||setgid(1000)||setuid(1000)||
                 prctl(PR_SET_PDEATHSIG,SIGKILL)||getppid()==1))_exit(126);
        execv(args[0],args);perror("FAIL exec framework candidate");_exit(127);
    }
    return p;
}

static int fw_wait(pid_t *pid,unsigned ms)
{
    int64_t deadline=now_ms()+ms;int status;
    while(!interrupted&&now_ms()<deadline) {
        pid_t r=waitpid(*pid,&status,WNOHANG);
        if(r==*pid){*pid=-1;return WIFEXITED(status)&&WEXITSTATUS(status)==0?0:-1;}
        if(r<0&&errno!=EINTR)return -1;
        usleep(100000);
    }
    return -1;
}

static int fw_result(const char *mode,pid_t pid)
{
    char path[PATH_MAX],buf[2048],want[64];int fd;ssize_t n;
    int64_t deadline=now_ms()+180000;
    snprintf(path,sizeof(path),"%s/results/%s.txt",fw_root,mode);
    for(;;) {
        fd=open(path,O_RDONLY|O_CLOEXEC);if(fd>=0)break;
        if(interrupted||now_ms()>deadline||kill(pid,0))return -1;
        {char procpath[128],line[4096],*tail;FILE *proc;
         snprintf(procpath,sizeof(procpath),"/proc/%ld/stat",(long)pid);proc=fopen(procpath,"r");
         if(!proc)return -1;tail=fgets(line,sizeof(line),proc);fclose(proc);
         if(!tail||(tail=strrchr(line,')'))==NULL||tail[2]=='Z')return -1;}
        usleep(100000);
    }
    n=read(fd,buf,sizeof(buf)-1);close(fd);if(n<=0)return -1;buf[n]=0;
    snprintf(want,sizeof(want),"PASS %s:",mode);if(!strstr(buf,want))return -1;
    printf("RESULT %s pid=%ld\n%s",mode,(long)pid,buf);
    snprintf(path,sizeof(path),"%s.maps",mode);if(fw_save(pid,"maps",path))return -1;
    snprintf(path,sizeof(path),"%s.status",mode);if(fw_save(pid,"status",path))return -1;
    return 0;
}

/* Reap only our children, including dexopt/zygote orphans adopted by subreaper. */
static int fw_cleanup_children(void)
{
    int round,status;
    for(round=0;round<40;round++) {
        DIR *proc=opendir("/proc");struct dirent *e;int found=0;
        if(!proc)return -1;
        while((e=readdir(proc))) {
            long pid,ppid;char *end,path[128],line[4096],*tail;FILE *f;
            pid=strtol(e->d_name,&end,10);if(*end||pid<=0||pid==getpid())continue;
            snprintf(path,sizeof(path),"/proc/%ld/stat",pid);f=fopen(path,"r");if(!f)continue;
            tail=fgets(line,sizeof(line),f);fclose(f);if(!tail)continue;
            tail=strrchr(line,')');if(!tail||sscanf(tail+1," %*c %ld",&ppid)!=1||ppid!=getpid())continue;
            found++;kill((pid_t)pid,round<5?SIGTERM:SIGKILL);
        }
        closedir(proc);
        while(waitpid(-1,&status,WNOHANG)>0){}
        if(!found){printf("PASS framework owned descendants reaped\n");return 0;}
        usleep(100000);
    }
    return -1;
}

/* Only beneath the exact per-run cgroup created above; never unlink files. */
static int fw_prune_group(const char *path)
{
    DIR *d=opendir(path);struct dirent *e;int bad=0;
    if(!d)return errno==ENOENT?0:-1;
    while((e=readdir(d))) {
        char childpath[PATH_MAX];struct stat st;
        if(e->d_name[0]=='.')continue;
        if(snprintf(childpath,sizeof(childpath),"%s/%s",path,e->d_name)>=(int)sizeof(childpath)){bad=1;break;}
        if(lstat(childpath,&st)){bad=1;break;}
        if(S_ISDIR(st.st_mode)&&fw_prune_group(childpath)){bad=1;break;}
    }
    closedir(d);if(!bad&&rmdir(path))bad=1;
    return bad?-1:0;
}

static int fw_installd_socket(void)
{
    struct sockaddr_un addr;
    int fd=socket(AF_UNIX,SOCK_STREAM,0);
    if(fd<0)return -1;
    memset(&addr,0,sizeof(addr));addr.sun_family=AF_UNIX;
    strcpy(addr.sun_path,"/dev/socket/installd");
    if(bind(fd,(struct sockaddr*)&addr,sizeof(addr))||chown(addr.sun_path,1000,1000)||
            chmod(addr.sun_path,0600)){close(fd);return -1;}
    return fd;
}

static int fw_log_stage(pid_t pid,const char *text)
{
    char needle[256],*buf=malloc(1024*1024+1);int n,found=0;
    if(!buf)return 0;
    snprintf(needle,sizeof(needle),"SystemServer[%ld]: %s",(long)pid,text);
    n=klogctl(3,buf,1024*1024);
    if(n>0){buf[n]=0;found=strstr(buf,needle)!=NULL;}
    free(buf);return found;
}

static pid_t fw_find_child(pid_t parent,const char *comm)
{
    DIR *proc=opendir("/proc");struct dirent *e;pid_t found=-1;
    if(!proc)return -1;
    while((e=readdir(proc))) {
        char path[128],line[4096],name[64],*tail;long pid,ppid;char *end;FILE *f;
        pid=strtol(e->d_name,&end,10);if(*end||pid<=0)continue;
        snprintf(path,sizeof(path),"/proc/%ld/stat",pid);f=fopen(path,"r");if(!f)continue;
        tail=fgets(line,sizeof(line),f);fclose(f);
        if(!tail||(tail=strrchr(line,')'))==NULL||sscanf(tail+1," %*c %ld",&ppid)!=1||ppid!=parent)continue;
        snprintf(path,sizeof(path),"/proc/%ld/comm",pid);f=fopen(path,"r");if(!f)continue;
        tail=fgets(name,sizeof(name),f);fclose(f);
        if(tail){name[strcspn(name,"\r\n")]=0;if(!strcmp(name,comm)){found=(pid_t)pid;break;}}
    }
    closedir(proc);return found;
}

static int fw_file_contains(const char *name,const char *needle)
{
    char path[PATH_MAX],buf[16384];int fd;ssize_t n;
    snprintf(path,sizeof(path),"%s/%s",fw_root,name);
    fd=open(path,O_RDONLY|O_CLOEXEC);if(fd<0)return 0;
    n=read(fd,buf,sizeof(buf)-1);close(fd);if(n<=0)return 0;buf[n]=0;
    return strstr(buf,needle)!=NULL;
}

static int fw_bind_app(void)
{
    char path[PATH_MAX];struct stat source,original,bound;
    snprintf(path,sizeof(path),"%s/app_process",fw_root);
    if(stat(path,&source)||!S_ISREG(source.st_mode)||stat("/system/bin/app_process",&original)||
            mount(path,"/system/bin/app_process",NULL,MS_BIND,NULL)||
            mount(NULL,"/system/bin/app_process",NULL,MS_BIND|MS_REMOUNT|MS_RDONLY,NULL)||
            stat("/system/bin/app_process",&bound)||source.st_dev!=bound.st_dev||source.st_ino!=bound.st_ino)return -1;
    printf("PASS readonly app_process self-reexec bind candidate_inode=%llu original_inode=%llu\n",
           (unsigned long long)source.st_ino,(unsigned long long)original.st_ino);
    return 0;
}

#include "../netdtest/isolation.h"
#include "../voldtest/storage.h"
#include "media.h"
#include "keystore.h"
#include "properties.h"

/* Match the supplied target vendor's app graphics access on fresh inodes.
 * Never chmod/chown the installed devtmpfs nodes or expose fb0 to apps. */
static int fw_app_graphics(int *mounted,int *bound)
{
    const char *names[]={"ion","kgsl-3d0"};const mode_t modes[]={0664,0666};
    char directory[PATH_MAX],source[PATH_MAX],target[128];int i;struct stat original,node,visible;
    snprintf(directory,sizeof(directory),"%s/app-graphics",fw_root);
    if(mkdir(directory,0700)||mount("tmpfs",directory,"tmpfs",MS_NOSUID|MS_NOEXEC,"mode=0700,size=64k"))return -1;
    *mounted=1;
    for(i=0;i<2;i++) {
        snprintf(target,sizeof(target),"/dev/%s",names[i]);snprintf(source,sizeof(source),"%s/%s",directory,names[i]);
        if(lstat(target,&original)||!S_ISCHR(original.st_mode)||
                mknod(source,S_IFCHR|modes[i],original.st_rdev)||chown(source,1000,1000)||chmod(source,modes[i])||
                lstat(source,&node)||!S_ISCHR(node.st_mode)||node.st_rdev!=original.st_rdev||
                node.st_uid!=1000||node.st_gid!=1000||(node.st_mode&07777)!=modes[i]||
                (node.st_dev==original.st_dev&&node.st_ino==original.st_ino)||
                mount(source,target,NULL,MS_BIND,NULL))return -1;
        (*bound)++;
        if(lstat(target,&visible)||visible.st_dev!=node.st_dev||visible.st_ino!=node.st_ino)return -1;
        printf("APP_GRAPHICS name=%s rdev=%lu uid=%u gid=%u mode=%o private_inode=%llu original_inode=%llu\n",
               names[i],(unsigned long)node.st_rdev,(unsigned)node.st_uid,(unsigned)node.st_gid,(unsigned)(node.st_mode&07777),
               (unsigned long long)node.st_ino,(unsigned long long)original.st_ino);
    }
    printf("PASS private app graphics: ion=0664 system:system kgsl-3d0=0666 system:system; original nodes unchanged, fb0 remains restricted\n");
    return 0;
}

static int fw_app_snapshot(pid_t zygote,pid_t system_server)
{
    DIR *proc=opendir("/proc");struct dirent *e;unsigned count=0;
    if(!proc)return -1;
    while((e=readdir(proc))) {
        char path[128],line[4096],name[64],*end,*tail;long pid,ppid;FILE *f;
        pid=strtol(e->d_name,&end,10);if(*end||pid<=0||pid==system_server)continue;
        snprintf(path,sizeof(path),"/proc/%ld/stat",pid);f=fopen(path,"r");if(!f)continue;
        tail=fgets(line,sizeof(line),f);fclose(f);
        if(!tail||(tail=strrchr(line,')'))==NULL||sscanf(tail+1," %*c %ld",&ppid)!=1||ppid!=zygote)continue;
        if(++count>16){closedir(proc);return -1;}
        snprintf(name,sizeof(name),"app-%ld.status",pid);
        if(fw_save((pid_t)pid,"status",name)){closedir(proc);return -1;}
        snprintf(name,sizeof(name),"app-%ld.maps",pid);
        if(fw_save((pid_t)pid,"maps",name)){closedir(proc);return -1;}
        printf("OWNED application resident=%ld zygote=%ld\n",pid,(long)zygote);
    }
    closedir(proc);return 0;
}

static int fw_system_server(int display_server,int query_server,int network_server,int storage_server,int media_server,int keystore_server,int app_server,unsigned hold_seconds,int resident)
{
    char path[PATH_MAX],app[PATH_MAX],service[PATH_MAX],socketpath[108],bootarg[PATH_MAX+32];
    struct sockaddr_un zaddr;struct sigaction sa;
    int zfd=-1,ifd=-1,bound=0,ok=0,sockets=0,original=0,usr_bind=0;pid_t manager=-1,installd=-1,zygote=-1,system_server=-1,probe_service=-1,health=-1;
    int64_t deadline;
    pid_t netd=-1,properties=-1,vold=-1,media=-1,keystore=-1,display_holder=-1;int nfds[]={-1,-1,-1},i,vfd=-1,key_mount=0,graphics_mount=0,graphics_bound=0;
    const char *nnames[]={"netd","dnsproxyd","mdns"};
    const char *stage="system-server environment";
    if(strlen(fw_root)>sizeof(socketpath)-14||probe()!=8||require_idle_devices(1))return 1;
    if(fw_prepare()||candidate_egl(fw_root)||fw_bind_app())return 1;
    if(app_server) {
        char bootclasspath[8192];const char *base=getenv("BOOTCLASSPATH");
        if(!base||snprintf(bootclasspath,sizeof(bootclasspath),"%s:%s/probe.jar",base,fw_root)>=(int)sizeof(bootclasspath)||
                setenv("BOOTCLASSPATH",bootclasspath,1))return 1;
        printf("PASS application bootclasspath: shared environment for zygote/installd/dexopt; no per-VM append\n");
    }
    memset(&sa,0,sizeof(sa));sa.sa_handler=stop_requested;sigemptyset(&sa.sa_mask);
    sigaction(SIGINT,&sa,NULL);sigaction(SIGTERM,&sa,NULL);sigaction(SIGHUP,&sa,NULL);sigaction(SIGPIPE,&sa,NULL);
    if(prctl(PR_SET_CHILD_SUBREAPER,1))return 1;
    if(app_server) {
        stage="private app graphics device access";
        if(fw_app_graphics(&graphics_mount,&graphics_bound))goto cleanup;
    }
    if(query_server) {
        stage="private usr input maps";
        snprintf(path,sizeof(path),"%s/usr",fw_root);
        if(mount(path,"/system/usr",NULL,MS_BIND,NULL))goto cleanup;
        usr_bind=1;
        if(mount(NULL,"/system/usr",NULL,MS_BIND|MS_REMOUNT|MS_RDONLY,NULL))goto cleanup;
        printf("NAMESPACE candidate usr readonly; installed ICU/bmd/tzdata retained with input maps\n");
    }
    if(network_server) {
        /* Preserve SELinux's existing submount before replacing sysfs. */
        stage="preserve SELinux API";
        snprintf(path,sizeof(path),"%s/selinux-api",fw_root);
        if(mkdir(path,0700)||mount("/sys/fs/selinux",path,NULL,MS_BIND,NULL))goto cleanup;
        stage="private network and properties";
        strcpy(net_root,fw_root);
        if(net_prepare())goto cleanup;
        sockets=1;
        if(mount(path,"/sys/fs/selinux",NULL,MS_BIND,NULL)||
                mount(NULL,"/sys/fs/selinux",NULL,MS_BIND|MS_REMOUNT|MS_RDONLY,NULL))goto cleanup;
        /* Both APIs write a query, not policy. Keep enforce/load readonly. */
        {const char *queries[]={"context","access"};unsigned q;char target[128];
         for(q=0;q<2;q++) {
             snprintf(path,sizeof(path),"%s/selinux-api/%s",fw_root,queries[q]);
             snprintf(target,sizeof(target),"/sys/fs/selinux/%s",queries[q]);
             if(mount(path,target,NULL,MS_BIND,NULL))goto cleanup;
         }}
        snprintf(path,sizeof(path),"%s/selinux-api",fw_root);if(umount(path))goto cleanup;
        printf("PASS preserved SELinux API (readonly controls; writable context/access queries)\n");
        properties=fw_prop_start();if(properties<0)goto cleanup;
        if(storage_server) {
            stage="private storage and real vold";
            if(storage_prepare())goto cleanup;
            vfd=net_socket("vold",1000);if(vfd<0)goto cleanup;
            snprintf(path,sizeof(path),"%s/vold",fw_root);
            {char *args[]={path,NULL};vold=fw_launch(args,"vold.log",vfd,"vold");}
            close(vfd);vfd=-1;if(vold<0)goto cleanup;
            printf("OWNED storage vold=%ld\n",(long)vold);
            snprintf(path,sizeof(path),"%ld",(long)vold);if(net_ns(path,"vold-net.ns"))goto cleanup;
        }
        if(net_bind("iptables")||net_bind("ip6tables")||net_bind("ip")||net_bind("tc"))goto cleanup;
        for(i=0;i<3;i++) {
            char key[64],value[24];
            nfds[i]=net_socket(nnames[i],i==1?3003:1000);if(nfds[i]<0)goto cleanup;
            snprintf(key,sizeof(key),"ANDROID_SOCKET_%s",nnames[i]);
            snprintf(value,sizeof(value),"%d",nfds[i]);if(setenv(key,value,1))goto cleanup;
        }
        snprintf(path,sizeof(path),"%s/netd",fw_root);
        {char *args[]={path,NULL};netd=fw_launch(args,"netd.log",-1,NULL);}
        for(i=0;i<3;i++) {
            char key[64];close(nfds[i]);nfds[i]=-1;
            snprintf(key,sizeof(key),"ANDROID_SOCKET_%s",nnames[i]);unsetenv(key);
        }
        if(netd<0)goto cleanup;
        printf("OWNED network netd=%ld\n",(long)netd);
        snprintf(path,sizeof(path),"%ld",(long)netd);
        if(net_ns(path,"netd-net.ns"))goto cleanup;
    } else {
    stage="private socket view";
    snprintf(path,sizeof(path),"%s/original-sockets",fw_root);
    if(mkdir(path,0755)||mount("/dev/socket",path,NULL,MS_BIND,NULL))goto cleanup;
    original=1;
    if(mount("tmpfs","/dev/socket","tmpfs",MS_NOSUID|MS_NODEV,"mode=0755"))goto cleanup;
    sockets=1;
    snprintf(path,sizeof(path),"%s/original-sockets/property_service",fw_root);
    if(symlink(path,"/dev/socket/property_service"))goto cleanup;
    }
    stage="private cgroups";if(fw_cgroups())goto cleanup;
    snprintf(path,sizeof(path),"%s/results",fw_root);if(fw_dir(path,0771,1000,1000))goto cleanup;
    snprintf(app,sizeof(app),"%s/app_process",fw_root);snprintf(service,sizeof(service),"%s/service",fw_root);
    snprintf(path,sizeof(path),"%s/servicemanager",fw_root);
    {char *args[]={path,NULL};manager=fw_launch(args,"servicemanager.log",-1,NULL);}
    if(manager<0)goto cleanup;
    if(keystore_server) {
        char directory[PATH_MAX];
        stage="real software keystore readiness";
        snprintf(directory,sizeof(directory),"%s/keystore-data",fw_root);
        if(mkdir(directory,0700)||mount("tmpfs",directory,"tmpfs",MS_NODEV|MS_NOSUID|MS_NOEXEC,"size=1m,mode=0700,uid=1017,gid=1017"))goto cleanup;
        key_mount=1;
        printf("PASS keystore storage: fresh private tmpfs mode=0700 uid=1017 gid=1017\n");
        snprintf(path,sizeof(path),"%s/keystore",fw_root);
        {char *args[]={path,directory,NULL};keystore=fw_launch(args,"keystore.log",-1,"keystore");}
        if(keystore<0)goto cleanup;
        printf("OWNED keystore pid=%ld\n",(long)keystore);
        deadline=now_ms()+15000;
        while(!interrupted&&now_ms()<deadline) {
            if(!alive(&keystore,"candidate keystore")||!alive(&manager,"candidate servicemanager"))goto cleanup;
            {char *args[]={service,"check","android.security.keystore",NULL};probe_service=fw_launch(args,"keystore-ready.txt",-1,NULL);}
            if(probe_service<0||fw_wait(&probe_service,3000))goto cleanup;
            if(fw_file_contains("keystore-ready.txt","Service android.security.keystore: found"))break;
            usleep(100000);
        }
        if(!fw_file_contains("keystore-ready.txt","Service android.security.keystore: found"))goto cleanup;
    }
    if(media_server) {
        stage="real mediaserver readiness (discard HAL)";
        snprintf(path,sizeof(path),"%s/mediaserver",fw_root);
        {char *args[]={path,NULL};media=fw_launch(args,"mediaserver.log",-1,"media");}
        if(media<0)goto cleanup;
        printf("OWNED media mediaserver=%ld\n",(long)media);
        deadline=now_ms()+15000;
        while(!interrupted&&now_ms()<deadline) {
            if(!alive(&media,"candidate mediaserver")||!alive(&manager,"candidate servicemanager"))goto cleanup;
            {char *args[]={service,"list",NULL};probe_service=fw_launch(args,"media-ready.txt",-1,NULL);}
            if(probe_service<0||fw_wait(&probe_service,3000))goto cleanup;
            if(fw_file_contains("media-ready.txt","android.media.IAudioFlinger")&&
                    fw_file_contains("media-ready.txt","android.media.IAudioPolicyService")&&
                    fw_file_contains("media-ready.txt","android.media.IMediaPlayerService")&&
                    fw_file_contains("media-ready.txt","android.hardware.ICameraService"))break;
            usleep(100000);
        }
        if(!fw_file_contains("media-ready.txt","android.media.IAudioFlinger")||
                !fw_file_contains("media-ready.txt","android.media.IAudioPolicyService")||
                !fw_file_contains("media-ready.txt","android.media.IMediaPlayerService")||
                !fw_file_contains("media-ready.txt","android.hardware.ICameraService")||
                fw_save(media,"maps","mediaserver.maps")||fw_save(media,"status","mediaserver.status")||
                fw_save(media,"mountinfo","mediaserver.mountinfo"))goto cleanup;
        printf("PASS real mediaserver registered audio_flinger/audio_policy/player/camera; default discard HAL only\n");
    }
    if(display_server) {
        stage="SurfaceFlinger readiness";
        snprintf(path,sizeof(path),"%s/surfaceflinger",fw_root);
        {char *args[]={path,NULL};server=fw_launch(args,"surfaceflinger.log",-1,NULL);}
        if(server<0)goto cleanup;
        printf("OWNED display surfaceflinger=%ld\n",(long)server);
        snprintf(path,sizeof(path),"%s/jason-sftest",fw_root);
        {char *args[]={path,"--wait-sf",fw_root,NULL};probe_service=fw_launch(args,"sf-ready.txt",-1,NULL);}
        if(probe_service<0||fw_wait(&probe_service,15000)||!fw_file_contains("sf-ready.txt","PASS SF ready")||
                !alive(&server,"candidate SurfaceFlinger")||save_sf_maps(fw_root))goto cleanup;
        stage="healthd batterypropreg readiness";
        snprintf(path,sizeof(path),"%s/healthd",fw_root);
        {char *args[]={path,NULL};health=fw_launch(args,"healthd.log",-1,NULL);}
        if(health<0)goto cleanup;
        printf("OWNED battery healthd=%ld\n",(long)health);
        deadline=now_ms()+10000;
        while(!interrupted&&now_ms()<deadline) {
            if(!alive(&health,"candidate healthd")||!alive(&manager,"candidate servicemanager"))goto cleanup;
            {char *args[]={service,"check","batterypropreg",NULL};probe_service=fw_launch(args,"battery-ready.txt",-1,NULL);}
            if(probe_service<0||fw_wait(&probe_service,3000))goto cleanup;
            if(fw_file_contains("battery-ready.txt","Service batterypropreg: found"))break;
            usleep(100000);
        }
        if(!fw_file_contains("battery-ready.txt","Service batterypropreg: found")||
                fw_save(health,"maps","healthd.maps")||fw_save(health,"status","healthd.status"))goto cleanup;
    }
    snprintf(path,sizeof(path),"%s/installd",fw_root);ifd=fw_installd_socket();if(ifd<0)goto cleanup;
    {char *args[]={path,NULL};installd=fw_launch(args,"installd.log",ifd,"installd");}
    if(installd<0)goto cleanup;close(ifd);ifd=-1;
    if(app_server)strcpy(socketpath,"/dev/socket/zygote");
    else snprintf(socketpath,sizeof(socketpath),"%s/zygote.sock",fw_root);
    memset(&zaddr,0,sizeof(zaddr));zaddr.sun_family=AF_UNIX;strcpy(zaddr.sun_path,socketpath);
    zfd=socket(AF_UNIX,SOCK_STREAM,0);if(zfd<0||bind(zfd,(struct sockaddr*)&zaddr,sizeof(zaddr)))goto cleanup;
    bound=1;if(chmod(socketpath,0660)||chown(socketpath,0,1000))goto cleanup;
    if(app_server)printf("PASS application socket=/dev/socket/zygote mode=0660 uid=0 gid=1000 (private tmpfs socket view)\n");
    stage="zygote/system_server startup";
    snprintf(bootarg,sizeof(bootarg),"-Xbootclasspath/a:%s/probe.jar",fw_root);
    if(app_server) {
        char *args[]={app,"-Xzygote","/system/bin","--zygote","--start-system-server",NULL};
        zygote=fw_launch(args,"zygote.log",zfd,"zygote");
    } else {
        char *args[]={app,bootarg,"-Xzygote","/system/bin","--zygote","--start-system-server",NULL};
        zygote=fw_launch(args,"zygote.log",zfd,"zygote");
    }
    if(zygote<0)goto cleanup;close(zfd);zfd=-1;
    printf("OWNED systemserver supervisor=%ld servicemanager=%ld installd=%ld zygote=%ld\n",(long)getpid(),(long)manager,(long)installd,(long)zygote);
    deadline=now_ms()+(display_server?180000:60000);
    while(!interrupted&&now_ms()<deadline) {
        {pid_t found=fw_find_child(zygote,"system_server");if(found>0&&system_server!=found){system_server=found;printf("SYSTEM_SERVER observed pid=%ld\n",(long)system_server);}}
        if(!alive(&manager,"candidate servicemanager")||!alive(&installd,"candidate installd")||!alive(&zygote,"candidate zygote"))goto cleanup;
        if(display_server&&!alive(&server,"candidate SurfaceFlinger"))goto cleanup;
        if(display_server&&!alive(&health,"candidate healthd"))goto cleanup;
        if(network_server&&(!alive(&netd,"candidate netd")||!alive(&properties,"private property service")))goto cleanup;
        if(storage_server&&!alive(&vold,"candidate vold"))goto cleanup;
        if(media_server&&!alive(&media,"candidate mediaserver"))goto cleanup;
        if(keystore_server&&!alive(&keystore,"candidate keystore"))goto cleanup;
        if(system_server>0) {
            stage=display_server?"default display/PackageManager/activity":"system_server bootstrap";
            {char *args[]={service,"list",NULL};probe_service=fw_launch(args,"service-list.txt",-1,NULL);}
            if(probe_service<0||fw_wait(&probe_service,5000))goto cleanup;
            if(fw_file_contains("service-list.txt","android.os.IPowerManager")&&
                    fw_file_contains("service-list.txt","com.android.internal.app.IBatteryStats")&&
                    fw_file_contains("service-list.txt","com.android.internal.app.IUsageStats")&&
                    fw_file_contains("service-list.txt","com.android.internal.app.IAppOpsService")&&
                    fw_log_stage(system_server,"Display Manager")&&
                    (!display_server||(fw_log_stage(system_server,"Package Manager")&&
                    fw_file_contains("service-list.txt","android.content.pm.IPackageManager")&&
                    fw_file_contains("service-list.txt","android.app.IActivityManager")))&&
                    (!query_server||(fw_file_contains("service-list.txt","android.view.IWindowManager")&&
                    fw_file_contains("service-list.txt","android.hardware.input.IInputManager")))&&
                    (!network_server||(fw_file_contains("service-list.txt","android.os.INetworkManagementService")&&
                    fw_log_stage(system_server,"NetworkStats Service")))&&
                    (!storage_server||(fw_log_stage(system_server,"Notification Manager")&&
                    fw_file_contains("service-list.txt","android.app.INotificationManager")))&&
                    (!media_server||(fw_log_stage(system_server,"Dock Observer")&&
                    fw_file_contains("service-list.txt","android.media.IAudioService"))))break;
        }
        usleep(500000);
    }
    if(system_server<=0||!fw_file_contains("service-list.txt","android.os.IPowerManager")||
            !fw_file_contains("service-list.txt","com.android.internal.app.IBatteryStats")||
            !fw_file_contains("service-list.txt","com.android.internal.app.IUsageStats")||
            !fw_file_contains("service-list.txt","com.android.internal.app.IAppOpsService")||
            !fw_log_stage(system_server,"Display Manager")) {
        fprintf(stderr,"FAIL system_server did not finish ActivityManager bootstrap\n");goto cleanup;
    }
    printf("SYSTEM_SERVER bootstrap pid=%ld; reached Display Manager after ActivityManager.main\n",(long)system_server);
    if(fw_save(system_server,"maps","system-server.maps")||fw_save(system_server,"status","system-server.status"))goto cleanup;
    if(!alive(&manager,"candidate servicemanager")||!alive(&installd,"candidate installd")||!alive(&zygote,"candidate zygote"))goto cleanup;
    if(fw_save(system_server,"cgroup","system-server.cgroup"))goto cleanup;
    printf("PASS Binder registry contains power + batterystats/usagestats/appops; ActivityManager.main returned\n");
    if(display_server) {
        if(!fw_log_stage(system_server,"Package Manager")||
                !fw_file_contains("service-list.txt","android.content.pm.IPackageManager")||
                !fw_file_contains("service-list.txt","android.app.IActivityManager")) {
            fprintf(stderr,"FAIL default display/PackageManager/activity boundary not reached\n");goto cleanup;
        }
        snprintf(path,sizeof(path),"%s/dumpsys",fw_root);
        {char *args[]={path,"display",NULL};probe_service=fw_launch(args,"display.dump",-1,NULL);}
        if(probe_service<0||fw_wait(&probe_service,5000)||!fw_file_contains("display.dump","mDisplayId=0"))goto cleanup;
        {char *args[]={path,"SurfaceFlinger",NULL};probe_service=fw_launch(args,"surfaceflinger.dump",-1,NULL);}
        if(probe_service<0||fw_wait(&probe_service,5000)||!alive(&server,"candidate SurfaceFlinger")||save_sf_maps(fw_root))goto cleanup;
        printf("PASS default display + PackageManager + Binder package/activity registered\n");
    }
    if(query_server) {
        int round;char result[PATH_MAX],name[64];
        stage="read-only framework queries";
        for(round=0;round<3&&!interrupted;round++) {
            snprintf(name,sizeof(name),"query-%d.txt",round);
            snprintf(result,sizeof(result),"%s/%s",fw_root,name);
            {char *args[]={app,"/system/bin","retro.jason.FrameworkQuery",result,NULL};probe_service=fw_launch(args,"query.log",-1,NULL);}
            if(probe_service<0||fw_wait(&probe_service,8000)||!fw_file_contains(name,"PASS queries: remote Activity/Package/Display/Input")||
                    !alive(&zygote,"candidate zygote")||!alive(&server,"candidate SurfaceFlinger")||
                    !alive(&health,"candidate healthd")||fw_find_child(zygote,"system_server")!=system_server)goto cleanup;
            printf("PASS read-only query round=%d\n",round);
            if(round<2)usleep(2000000);
        }
        if(interrupted)goto cleanup;
        snprintf(path,sizeof(path),"%s/dumpsys",fw_root);
        {char *args[]={path,"input",NULL};probe_service=fw_launch(args,"input.dump",-1,NULL);}
        if(probe_service<0||fw_wait(&probe_service,5000)||fw_save(system_server,"status","system-server-final.status")||
                !alive(&zygote,"candidate zygote")||!alive(&manager,"candidate servicemanager")||
                !alive(&installd,"candidate installd")||!alive(&server,"candidate SurfaceFlinger")||!alive(&health,"candidate healthd"))goto cleanup;
        printf("PASS read-only Activity/Package/Display/Input queries: 3 rounds; %s\n",
               storage_server?"isolated netd/vold":network_server?"isolated netd; no vold":"no native network/storage daemon started");
    }
    if(network_server) {
        int round;char result[PATH_MAX],name[64];
        stage="real NetworkManagementService remote queries";
        if(!fw_log_stage(system_server,"NetworkStats Service"))goto cleanup;
        for(round=0;round<3&&!interrupted;round++) {
            snprintf(name,sizeof(name),"network-%d.txt",round);
            snprintf(result,sizeof(result),"%s/%s",fw_root,name);
            {char *args[]={app,"/system/bin","retro.jason.NetworkQuery",result,storage_server?"storage":NULL,NULL};
                probe_service=fw_launch(args,"network-query.log",-1,NULL);}
            if(probe_service<0||fw_wait(&probe_service,8000)||
                    !fw_file_contains(name,"PASS network: real remote NMS/netd")||
                    !alive(&netd,"candidate netd")||!alive(&properties,"private property service")||
                    fw_find_child(zygote,"system_server")!=system_server)goto cleanup;
            printf("PASS remote NMS/netd queries round=%d\n",round);usleep(1000000);
        }
        snprintf(path,sizeof(path),"%ld",(long)system_server);
        if(interrupted||fw_save(netd,"maps","netd.maps")||fw_save(netd,"status","netd.status")||
                net_ns(path,"system-server-net.ns")||
                fw_save(system_server,"wchan","system-server.wchan")||
                fw_prop_dump("properties-private-final.txt")||
                net_copy("/proc/self/mountinfo","private-mounts-final.txt")||
                net_copy("/proc/net/unix","private-unix.txt")||
                net_copy("/proc/net/dev","private-dev-after.txt"))goto cleanup;
        /* Capture the next blocking thread without altering its behavior. */
        kill(system_server,SIGQUIT);usleep(1000000);
        printf("PASS NetworkManagementService connected to real isolated netd; 3 remote query rounds\n");
    }
    if(storage_server) {
        int round;char name[64];
        for(round=0;round<3;round++) {
            snprintf(name,sizeof(name),"network-%d.txt",round);
            if(!fw_file_contains(name,"PASS storage: real remote MountService/vold"))goto cleanup;
        }
        if(!fw_log_stage(system_server,"Notification Manager")||!alive(&vold,"candidate vold")||
                fw_save(vold,"maps","vold.maps")||fw_save(vold,"status","vold.status")||
                net_copy("/proc/self/mountinfo","storage-mounts-final.txt")||
                storage_empty("/dev/block/vold")||storage_empty("/data/app-asec"))goto cleanup;
        printf("PASS MountService connected to real isolated vold; ASEC scan returned; NotificationManager registered\n");
    }
    if(media_server) {
        int round;char result[PATH_MAX],name[64];
        stage="real AudioService remote and PCM queries";
        if(!fw_log_stage(system_server,"Dock Observer")||!fw_file_contains("service-list.txt","android.media.IAudioService"))goto cleanup;
        for(round=0;round<3&&!interrupted;round++) {
            snprintf(name,sizeof(name),"media-%d.txt",round);snprintf(result,sizeof(result),"%s/%s",fw_root,name);
            {char *args[]={app,"/system/bin","retro.jason.MediaQuery",result,NULL};probe_service=fw_launch(args,"media-query.log",-1,NULL);}
            if(probe_service<0||fw_wait(&probe_service,10000)||
                    !fw_file_contains(name,"PASS media: real remote AudioService/AudioFlinger/AudioPolicyService")||
                    !alive(&media,"candidate mediaserver")||fw_find_child(zygote,"system_server")!=system_server)goto cleanup;
            printf("PASS remote audio + discard PCM round=%d\n",round);
        }
        if(interrupted)goto cleanup;
        snprintf(path,sizeof(path),"%s/dumpsys",fw_root);
        {char *args[]={path,"media.audio_flinger",NULL};probe_service=fw_launch(args,"audioflinger.dump",-1,NULL);}
        if(probe_service<0||fw_wait(&probe_service,5000))goto cleanup;
        {char *args[]={path,"media.audio_policy",NULL};probe_service=fw_launch(args,"audiopolicy.dump",-1,NULL);}
        if(probe_service<0||fw_wait(&probe_service,5000)||fw_save(media,"maps","mediaserver-final.maps")||
                fw_save(media,"status","mediaserver-final.status")||fw_save(media,"mountinfo","mediaserver-final.mountinfo")||
                fw_software_fds(media,"mediaserver","media"))goto cleanup;
        printf("PASS AudioService constructor returned; real remote audio + discard PCM: 3 rounds; no physical audio test\n");
    }
    if(keystore_server) {
        int round;char result[PATH_MAX],name[64];
        stage="real keystore Binder CRUD and software RSA";
        for(round=0;round<3&&!interrupted;round++) {
            snprintf(name,sizeof(name),"results/keystore-%d.txt",round);snprintf(result,sizeof(result),"%s/%s",fw_root,name);
            {char *args[]={app,"/system/bin","retro.jason.KeystoreQuery",result,NULL};probe_service=fw_launch(args,"keystore-query.log",-1,"system-query");}
            if(probe_service<0||fw_wait(&probe_service,15000)||
                    !fw_file_contains(name,"PASS keystore: real remote CRUD + software RSA-2048 sign/verify/delete")||
                    !alive(&keystore,"candidate keystore")||fw_find_child(zygote,"system_server")!=system_server)goto cleanup;
            printf("PASS real keystore CRUD + software RSA round=%d\n",round);
        }
        if(interrupted||fw_save(keystore,"maps","keystore-final.maps")||fw_save(keystore,"status","keystore-final.status")||
                fw_save(keystore,"mountinfo","keystore-final.mountinfo"))goto cleanup;
        {char proc[64],cwd[PATH_MAX];ssize_t n;
         snprintf(proc,sizeof(proc),"/proc/%ld/cwd",(long)keystore);n=readlink(proc,cwd,sizeof(cwd)-1);
         if(n<0)goto cleanup;cwd[n]=0;
         snprintf(result,sizeof(result),"%s/keystore-data",fw_root);
         if(strcmp(cwd,result))goto cleanup;
         printf("PASS keystore cwd=%s\n",cwd);}
        if(fw_software_fds(keystore,"keystore","keystore")||fw_keystore_storage())goto cleanup;
        printf("PASS real keystore: three UID1000 Binder CRUD/software RSA rounds; no persistent or hardware credentials\n");
    }
    if(app_server) {
        char result[PATH_MAX],child_result[PATH_MAX],line[256];FILE *f;long child_pid;pid_t child;
        stage="stock application zygote client";
        snprintf(result,sizeof(result),"%s/app-fork.txt",fw_root);
        snprintf(child_result,sizeof(child_result),"%s/results/zygote.txt",fw_root);
        {char *args[]={app,"/system/bin","retro.jason.AppForkQuery",result,child_result,NULL};probe_service=fw_launch(args,"app-fork.log",-1,NULL);}
        if(probe_service<0||fw_wait(&probe_service,15000)||
                !fw_file_contains("app-fork.txt","PASS app fork: stock Process.start through reserved zygote socket"))goto cleanup;
        f=fopen(result,"r");if(!f)goto cleanup;
        if(!fgets(line,sizeof(line),f)||!fgets(line,sizeof(line),f)||sscanf(line,"CHILD pid=%ld uid=1000 gid=1000 wrapper=false",&child_pid)!=1){fclose(f);goto cleanup;}
        fclose(f);child=(pid_t)child_pid;
        if(child<=0||fw_find_child(zygote,"jason-fw-app")!=child||fw_result("zygote",child)||
                fw_save(child,"cgroup","app-child.cgroup"))goto cleanup;
        printf("OWNED application probe=%ld zygote=%ld\n",(long)child,(long)zygote);
        deadline=now_ms()+10000;
        while(!interrupted&&!kill(child,0)&&now_ms()<deadline)usleep(100000);
        if(interrupted||!kill(child,0)||!alive(&zygote,"zygote after app fork")||fw_find_child(zygote,"system_server")!=system_server)goto cleanup;
        {int round;long home=-1;
         stage="real ActivityManager Home readiness";
         for(round=0;round<3&&!interrupted;round++) {
             char name[64];long pid=-1,uid=-1;
             snprintf(name,sizeof(name),"application-%d.txt",round);snprintf(result,sizeof(result),"%s/%s",fw_root,name);
             {char *args[]={app,"/system/bin","retro.jason.FrameworkQuery",result,"application",NULL};probe_service=fw_launch(args,"application-query.log",-1,NULL);}
             if(probe_service<0||fw_wait(&probe_service,10000)||!fw_file_contains(name,"PASS application: real AMS Home process + foreground task"))goto cleanup;
             f=fopen(result,"r");if(!f)goto cleanup;
             while(fgets(line,sizeof(line),f))if(sscanf(line,"HOME pid=%ld uid=%ld",&pid,&uid)==2)break;
             fclose(f);if(pid<=0||uid<10000||kill((pid_t)pid,0)||(round&&home!=pid))goto cleanup;
             home=pid;printf("PASS remote Home readiness round=%d pid=%ld uid=%ld\n",round,pid,uid);
             if(round<2)usleep(2000000);
         }
         if(interrupted)goto cleanup;
         if(fw_save((pid_t)home,"mountinfo","app-home.mountinfo"))goto cleanup;
         printf("PASS application activity: stable Home pid=%ld across three foreground task queries\n",home);}
        snprintf(path,sizeof(path),"%s/dumpsys",fw_root);
        {char *args[]={path,"activity","processes",NULL};probe_service=fw_launch(args,"activity-processes.dump",-1,NULL);}
        if(probe_service<0||fw_wait(&probe_service,5000))goto cleanup;
        {char *args[]={path,"activity","activities",NULL};probe_service=fw_launch(args,"activity-activities.dump",-1,NULL);}
        if(probe_service<0||fw_wait(&probe_service,5000)||net_copy("/proc/net/unix","private-unix-app-final.txt")||
                fw_app_snapshot(zygote,system_server))goto cleanup;
        stage="passive Home capture and framebuffer readback";
        snprintf(path,sizeof(path),"%s/dumpsys",fw_root);
        {char *args[]={path,"window",NULL};probe_service=fw_launch(args,"home-window.dump",-1,NULL);}
        if(probe_service<0||fw_wait(&probe_service,5000))goto cleanup;
        {char *args[]={path,"power",NULL};probe_service=fw_launch(args,"home-power.dump",-1,NULL);}
        if(probe_service<0||fw_wait(&probe_service,5000))goto cleanup;
        snprintf(path,sizeof(path),"%s/jason-sftest",fw_root);
        {char *args[]={path,"--observe-home",fw_root,NULL};probe_service=fw_launch(args,"home-capture.txt",-1,NULL);}
        if(probe_service<0||fw_wait(&probe_service,15000)||
                !fw_file_contains("home-capture.txt","PASS home observer: 3 read-only captures + 3 fb0 RGB matches; no layer/transaction/property writes"))goto cleanup;
        printf("PASS application pixels: three passive Home captures match fb0 RGB; no observer layer\n");
        printf("PASS application zygote: stock Process.start + uid1000 JNI/Parcel/input/data + child reaped\n");
        if(hold_seconds||resident) {
            char result[PATH_MAX],seconds[24],stop[PATH_MAX],late_root[PATH_MAX];
            int64_t started,last_query;int late_capture=0;struct stat st;const char *reason="timeout";
            stage="sustained display session";
            snprintf(result,sizeof(result),"%s/display-wakelock.txt",fw_root);
            /* The helper outlives the native deadline long enough for cleanup. */
            snprintf(seconds,sizeof(seconds),"%u",resident?0:hold_seconds<3590?hold_seconds+10:3600);
            {char *args[]={app,"/system/bin","retro.jason.DisplaySession",result,seconds,NULL};display_holder=fw_launch(args,"display-session.log",-1,"system-query");}
            if(display_holder<0)goto cleanup;
            deadline=now_ms()+5000;
            while(!interrupted&&now_ms()<deadline) {
                if(!alive(&display_holder,"display wake-lock holder"))goto cleanup;
                if(fw_file_contains("display-wakelock.txt","PASS display wake lock: UID1000 SCREEN_BRIGHT_WAKE_LOCK; screenOn=true"))break;
                usleep(100000);
            }
            if(interrupted||!fw_file_contains("display-wakelock.txt","PASS display wake lock: UID1000 SCREEN_BRIGHT_WAKE_LOCK; screenOn=true"))goto cleanup;
            if(fw_save(display_holder,"status","display-holder.status")||fw_save(display_holder,"maps","display-holder.maps"))goto cleanup;
            printf("OWNED display holder=%ld\n",(long)display_holder);
            printf("READY display session supervisor=%ld seconds=%u stop_file=%s/stop-display-session\n",(long)getpid(),hold_seconds,fw_root);
            snprintf(stop,sizeof(stop),"%s/stop-display-session",fw_root);
            started=last_query=now_ms();deadline=started+(int64_t)hold_seconds*1000;
            while(!interrupted&&(resident||now_ms()<deadline)) {
                if(!alive(&display_holder,"display wake-lock holder")||!alive(&server,"SurfaceFlinger")||
                        !alive(&zygote,"zygote")||!alive(&manager,"servicemanager")||!alive(&installd,"installd")||
                        !alive(&health,"healthd")||!alive(&netd,"netd")||!alive(&vold,"vold")||
                        !alive(&media,"mediaserver")||!alive(&keystore,"keystore")||!alive(&properties,"property writer")||
                        fw_find_child(zygote,"system_server")!=system_server)goto cleanup;
                if(!lstat(stop,&st)) {
                    if(!S_ISREG(st.st_mode)||st.st_uid!=0||st.st_nlink!=1||st.st_size!=0)goto cleanup;
                    reason="stop-file";break;
                }
                if(errno!=ENOENT)goto cleanup;
                if(!late_capture&&now_ms()-started>=65000) {
                    stage="late display capture";
                    snprintf(path,sizeof(path),"%s/dumpsys",fw_root);
                    {char *args[]={path,"power",NULL};probe_service=fw_launch(args,"display-session-power.dump",-1,NULL);}
                    if(probe_service<0||fw_wait(&probe_service,5000))goto cleanup;
                    /* Keep initial Home evidence intact when an app is opened.
                     * This read-only observer also captures the current scene. */
                    snprintf(late_root,sizeof(late_root),"%s/display-late",fw_root);
                    if(fw_dir(late_root,0700,0,0))goto cleanup;
                    snprintf(path,sizeof(path),"%s/jason-sftest",fw_root);
                    {char *args[]={path,"--observe-home",late_root,NULL};probe_service=fw_launch(args,"display-late/home-capture.txt",-1,NULL);}
                    if(probe_service<0||fw_wait(&probe_service,15000)||!fw_file_contains("display-late/home-capture.txt","PASS home observer: 3 read-only captures + 3 fb0 RGB matches; no layer/transaction/property writes"))goto cleanup;
                    printf("PASS display session late pixels elapsed_ms=%lld\n",(long long)(now_ms()-started));
                    late_capture=1;
                }
                if(now_ms()-last_query>=15000) {
                    stage="display session framework health query";
                    snprintf(result,sizeof(result),"%s/display-session-query.txt",fw_root);
                    {char *args[]={app,"/system/bin","retro.jason.FrameworkQuery",result,"session",NULL};probe_service=fw_launch(args,"display-session-query.log",-1,NULL);}
                    if(probe_service<0||fw_wait(&probe_service,10000)||!fw_file_contains("display-session-query.txt","PASS session: real AMS foreground task + display/input queries"))goto cleanup;
                    printf("SESSION display healthy elapsed_ms=%lld\n",(long long)(now_ms()-started));
                    last_query=now_ms();
                }
                stage="sustained display session";
                usleep(250000);
            }
            if(interrupted)reason="signal";
            printf("PASS display session stopped reason=%s elapsed_ms=%lld\n",reason,(long long)(now_ms()-started));
        }
    }
    ok=1;
cleanup:
    if(!ok)fprintf(stderr,"FAIL system_server stage=%s errno=%d (%s)\n",stage,errno,strerror(errno));
    if(!ok&&system_server>0){fw_save(system_server,"maps","system-server.maps");fw_save(system_server,"status","system-server.status");fw_save(system_server,"cgroup","system-server.cgroup");printf("SYSTEM_SERVER observed pid=%ld\n",(long)system_server);kill(system_server,SIGQUIT);usleep(1000000);}
    terminate_owned(&display_holder);terminate_owned(&probe_service);terminate_owned(&zygote);terminate_owned(&installd);terminate_owned(&health);terminate_owned(&server);terminate_owned(&manager);
    terminate_owned(&media);terminate_owned(&keystore);terminate_owned(&netd);terminate_owned(&vold);terminate_owned(&properties);
    if(fw_cleanup_children())ok=0;
    {const char *nodes[]={"/dev/ion","/dev/kgsl-3d0"};
     while(graphics_bound>0)if(umount(nodes[--graphics_bound]))ok=0;}
    if(graphics_mount){snprintf(path,sizeof(path),"%s/app-graphics",fw_root);if(umount(path))ok=0;else printf("PASS private app graphics tmpfs unmounted\n");}
    if(key_mount){snprintf(path,sizeof(path),"%s/keystore-data",fw_root);if(umount(path))ok=0;else printf("PASS keystore private tmpfs unmounted\n");}
    if(storage_server&&storage_cleanup())ok=0;
    if(vfd>=0)close(vfd);
    for(i=0;i<3;i++)if(nfds[i]>=0)close(nfds[i]);
    if(network_server&&umount(PROP_FILENAME))ok=0;
    if(ifd>=0)close(ifd);if(zfd>=0)close(zfd);
    if(bound&&unlink(socketpath)&&errno!=ENOENT)ok=0;
    if(sockets&&umount("/dev/socket"))ok=0;
    snprintf(path,sizeof(path),"%s/original-sockets",fw_root);
    if(original&&umount(path))ok=0;
    if(usr_bind&&umount("/system/usr"))ok=0;
    if(fw_acct_bind){if(umount("/acct"))ok=0;else fw_acct_bind=0;}
    if(fw_acct&&!fw_acct_bind){char group[128];snprintf(group,sizeof(group),"/acct/%s",fw_group);
        if(fw_acct_group&&fw_prune_group(group)){perror("FAIL remove owned cpuacct group");ok=0;}
        if(umount("/acct"))ok=0;fw_acct=0;}
    if(fw_cpu_bind){if(umount("/dev/cpuctl")){perror("FAIL unmount owned cpu view");ok=0;}else fw_cpu_bind=0;}
    if(fw_cpu&&!fw_cpu_bind){char group[128];snprintf(group,sizeof(group),"/dev/cpuctl/%s",fw_group);
        if(fw_cpu_group&&fw_prune_group(group)){perror("FAIL remove owned cpu group");ok=0;}
        if(umount("/dev/cpuctl"))ok=0;fw_cpu=0;}
    printf("%s %s gate: owned Binder/init services stopped and private mounts dropped\n",ok?"PASS":"FAIL",app_server?"application/system_server":keystore_server?"keystore/system_server":media_server?"media/system_server":storage_server?"storage/system_server":network_server?"network/system_server":query_server?"query/system_server":display_server?"display/system_server":"system_server bootstrap");
    return ok?0:1;
}

static int fw_run(const char *directory)
{
    char app[PATH_MAX],dalvik[PATH_MAX],jar[PATH_MAX],result[PATH_MAX],bootarg[PATH_MAX+32];
    char socketpath[108];struct sockaddr_un addr;struct sigaction sa;
    int s=-1,c=-1,ok=0,bound=0;pid_t vm=-1,zygote=-1,child=-1;const char *stage="environment";
    if(!realpath(directory,fw_root)||strlen(fw_root)>sizeof(socketpath)-14||probe()!=8||require_idle_devices(1))return 1;
    if(fw_prepare()||candidate_egl(fw_root)||fw_bind_app())return 1;
    memset(&sa,0,sizeof(sa));sa.sa_handler=stop_requested;sigemptyset(&sa.sa_mask);
    sigaction(SIGINT,&sa,NULL);sigaction(SIGTERM,&sa,NULL);sigaction(SIGHUP,&sa,NULL);sigaction(SIGPIPE,&sa,NULL);
    if(prctl(PR_SET_CHILD_SUBREAPER,1))return 1;
    if(!getenv("BOOTCLASSPATH")||!strstr(getenv("BOOTCLASSPATH"),"/system/framework/core.jar"))goto cleanup;
    stage="private cgroups";if(fw_cgroups())goto cleanup;
    snprintf(result,sizeof(result),"%s/results",fw_root);if(fw_dir(result,0771,1000,1000))goto cleanup;
    snprintf(app,sizeof(app),"%s/app_process",fw_root);snprintf(dalvik,sizeof(dalvik),"%s/dalvikvm",fw_root);
    snprintf(jar,sizeof(jar),"%s/probe.jar",fw_root);
    stage="Dalvik";snprintf(result,sizeof(result),"%s/results/dalvik.txt",fw_root);
    {char *args[]={dalvik,"-cp",jar,"retro.jason.FrameworkProbe","dalvik",result,NULL};vm=fw_launch(args,"dalvik.log",-1,NULL);}
    if(vm<0||fw_result("dalvik",vm)||fw_wait(&vm,10000))goto cleanup;
    printf("PASS Dalvik execution + clean exit\n");
    stage="app_process";snprintf(result,sizeof(result),"%s/results/runtime.txt",fw_root);
    {char *args[]={app,"/system/bin","retro.jason.FrameworkProbe","runtime",result,NULL};vm=fw_launch(args,"runtime.log",-1,NULL);}
    if(vm<0||fw_result("runtime",vm)||fw_wait(&vm,10000))goto cleanup;
    printf("PASS app_process JNI/Parcel execution + clean exit\n");
    stage="zygote preload/protocol";
    if(snprintf(socketpath,sizeof(socketpath),"%s/zygote.sock",fw_root)>=(int)sizeof(socketpath))goto cleanup;
    memset(&addr,0,sizeof(addr));addr.sun_family=AF_UNIX;strcpy(addr.sun_path,socketpath);
    s=socket(AF_UNIX,SOCK_STREAM,0);if(s<0||bind(s,(struct sockaddr*)&addr,sizeof(addr)))goto cleanup;
    bound=1;if(chmod(socketpath,0660)||chown(socketpath,0,1000))goto cleanup;
    snprintf(bootarg,sizeof(bootarg),"-Xbootclasspath/a:%s",jar);
    {char *args[]={app,bootarg,"-Xzygote","/system/bin","--zygote",NULL};zygote=fw_launch(args,"zygote.log",s,"zygote");}
    if(zygote<0)goto cleanup;
    close(s);s=-1;
    printf("OWNED zygote=%ld supervisor=%ld private_socket=%s (no system_server)\n",(long)zygote,(long)getpid(),socketpath);
    {
        int64_t deadline=now_ms()+180000;struct pollfd p;uint8_t reply[5];ssize_t got=0;char request[PATH_MAX+512];int n;
        c=socket(AF_UNIX,SOCK_STREAM,0);if(c<0)goto cleanup;
        while(connect(c,(struct sockaddr*)&addr,sizeof(addr))) {
            if(interrupted||now_ms()>deadline||!alive(&zygote,"zygote"))goto cleanup;
            usleep(100000);
        }
        n=snprintf(request,sizeof(request),"9\n--runtime-init\n--setuid=1000\n--setgid=1000\n--setgroups=1003,1004\n--target-sdk-version=19\n--nice-name=jason-fw-child\nretro.jason.FrameworkProbe\nzygote\n%s/results/zygote.txt\n",fw_root);
        if(write(c,request,n)!=n)goto cleanup;
        p.fd=c;p.events=POLLIN;
        while(got<5&&!interrupted&&now_ms()<deadline) {
            int r=poll(&p,1,100);ssize_t bytes;
            if(!alive(&zygote,"zygote"))goto cleanup;
            if(r<0&&errno!=EINTR)goto cleanup;if(r<=0)continue;
            bytes=read(c,reply+got,5-got);if(bytes<=0)goto cleanup;got+=bytes;
        }
        if(got!=5||reply[4])goto cleanup;
        {uint32_t net;memcpy(&net,reply,4);child=(pid_t)ntohl(net);}
        if(child<=0)goto cleanup;
    }
    close(c);c=-1;
    if(fw_result("zygote",child)||fw_save(zygote,"maps","zygote-parent.maps")||fw_save(zygote,"status","zygote-parent.status")||
            fw_save(child,"cgroup","zygote.cgroup"))goto cleanup;
    {
        int64_t deadline=now_ms()+10000;
        while(!kill(child,0)&&now_ms()<deadline&&!interrupted)usleep(100000);
        if(!kill(child,0)||!alive(&zygote,"zygote after child exit"))goto cleanup;
    }
    printf("PASS real zygote preload + protocol fork + uid1000 JNI/Parcel/input/data + child reaped\n");
    ok=1;
cleanup:
    if(!ok)fprintf(stderr,"FAIL framework stage=%s errno=%d (%s)\n",stage,errno,strerror(errno));
    terminate_owned(&vm);terminate_owned(&zygote);
    if(fw_cleanup_children())ok=0;
    if(c>=0)close(c);if(s>=0)close(s);
    if(bound&&unlink(socketpath)&&errno!=ENOENT)ok=0;
    if(fw_acct_bind){if(umount("/acct"))ok=0;else fw_acct_bind=0;}
    if(fw_acct&&!fw_acct_bind){char path[128];snprintf(path,sizeof(path),"/acct/%s",fw_group);
        if(fw_acct_group&&fw_prune_group(path)){perror("FAIL remove owned cpuacct group");ok=0;}
        if(umount("/acct"))ok=0;fw_acct=0;}
    if(fw_cpu_bind){if(umount("/dev/cpuctl"))ok=0;else fw_cpu_bind=0;}
    if(fw_cpu&&!fw_cpu_bind){char path[128];snprintf(path,sizeof(path),"/dev/cpuctl/%s",fw_group);
        if(fw_cpu_group&&fw_prune_group(path)){perror("FAIL remove owned cpu group");ok=0;}
        if(umount("/dev/cpuctl"))ok=0;fw_cpu=0;}
    printf("%s Framework gate: Dalvik/runtime/zygote; private mounts dropped, owned descendants stopped\n",ok?"PASS":"FAIL");
    return ok?0:1;
}

/* Recovery is confined to a dead supervisor's exact per-run subtree. */
static int fw_cleanup_stale(const char *directory,const char *number)
{
    char *end,mountpoint[PATH_MAX],group[PATH_MAX],proc[128];long owner=strtol(number,&end,10);
    const char *controllers[]={"cpu","cpuacct"};int i;struct stat st;struct statfs fs;
    if(*end||owner<=1||geteuid()!=0||!realpath(directory,fw_root)||statfs("/data",&fs)||
            (unsigned long)fs.f_type!=0x01021994UL)return 1;
    snprintf(proc,sizeof(proc),"/proc/%ld",owner);
    if(!stat(proc,&st)||errno!=ENOENT)return 1;
    if(syscall(__NR_unshare,CLONE_NEWNS)||mount(NULL,"/",NULL,MS_REC|MS_PRIVATE,NULL))return 1;
    for(i=0;i<2;i++) {
        snprintf(mountpoint,sizeof(mountpoint),"%s/audit-%s",fw_root,controllers[i]);
        if(mkdir(mountpoint,0700)||mount("none",mountpoint,"cgroup",MS_NOSUID|MS_NODEV|MS_NOEXEC,controllers[i]))return 1;
        snprintf(group,sizeof(group),"%s/jason-fw.%ld",mountpoint,owner);
        printf("RECOVERY dead supervisor=%ld exact_group=%s\n",owner,group);
        if(fw_prune_group(group)){perror("REFUSE stale group populated/unremovable");return 1;}
        if(umount(mountpoint))return 1;
    }
    printf("PASS stale owned cgroup recovery; no task moved or killed\n");return 0;
}

/* Explicit on-device session: disconnecting the invoking adb does not stop it.
 * No init changes, restart loop, or real-userdata persistence are installed. */
static int fw_background(void)
{
    char path[PATH_MAX];int log,in,pidfd,ready[2],status;pid_t pid;ssize_t received;
    snprintf(path,sizeof(path),"%s/display-session-supervisor.log",fw_root);
    log=open(path,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
    if(log<0)return -1;
    snprintf(path,sizeof(path),"%s/display-session.pid",fw_root);
    pidfd=open(path,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW|O_CLOEXEC,0600);
    if(pidfd<0){close(log);return -1;}
    if(pipe(ready)){close(pidfd);close(log);return -1;}
    pid=fork();
    if(pid<0){close(ready[0]);close(ready[1]);close(log);close(pidfd);return -1;}
    if(pid>0) {
        char line[32];int n=snprintf(line,sizeof(line),"%ld\n",(long)pid);
        int saved=write(pidfd,line,n)!=n;
        close(ready[1]);
        do{received=read(ready[0],&status,sizeof(status));}while(received<0&&errno==EINTR);
        close(ready[0]);
        if(received!=sizeof(status)||status){
            fprintf(stderr,"FAIL detached session setup status=%d bytes=%ld\n",received==sizeof(status)?status:-1,(long)received);
            saved=1;
        }
        close(pidfd);close(log);
        if(saved){kill(pid,SIGTERM);return -1;}
        printf("LAUNCHED display session supervisor=%ld log=%s/display-session-supervisor.log\n",(long)pid,fw_root);
        return 0;
    }
    close(pidfd);close(ready[0]);status=0;
    if(setsid()<0)status=errno;
    in=open("/dev/null",O_RDONLY|O_CLOEXEC);
    if(in<0||dup2(in,0)<0||dup2(log,1)<0||dup2(log,2)<0)status=errno;
    if(write(ready[1],&status,sizeof(status))!=sizeof(status))_exit(126);
    close(ready[1]);if(status)_exit(126);
    if(in>2)close(in);if(log>2)close(log);
    return 1;
}

int main(int argc,char **argv)
{
    setvbuf(stdout,NULL,_IONBF,0);setvbuf(stderr,NULL,_IONBF,0);
    if(argc==4&&!strcmp(argv[1],"--cleanup-stale-group"))return fw_cleanup_stale(argv[2],argv[3]);
    if(argc==2&&!strcmp(argv[1],"--prepare"))return fw_prepare()?1:0;
    if(argc==3&&!strcmp(argv[1],"--run"))return fw_run(argv[2]);
    if((argc==3||(argc==4&&!strcmp(argv[1],"--app-server")))&&(!strcmp(argv[1],"--system-server")||!strcmp(argv[1],"--display-server")||!strcmp(argv[1],"--query-server")||!strcmp(argv[1],"--network-server")||!strcmp(argv[1],"--storage-server")||!strcmp(argv[1],"--media-server")||!strcmp(argv[1],"--keystore-server")||!strcmp(argv[1],"--app-server")||!strcmp(argv[1],"--app-session"))) {
        unsigned hold_seconds=0;
        int resident=!strcmp(argv[1],"--app-session");
        int app=resident||!strcmp(argv[1],"--app-server");
        int keystore=app||!strcmp(argv[1],"--keystore-server");
        int media=keystore||!strcmp(argv[1],"--media-server");
        int storage=media||!strcmp(argv[1],"--storage-server");
        int network=storage||!strcmp(argv[1],"--network-server");
        int query=network||!strcmp(argv[1],"--query-server");
        if(argc==4) {
            char *end;unsigned long seconds;
            errno=0;seconds=strtoul(argv[3],&end,10);
            if(argv[3][0]<'0'||argv[3][0]>'9'||errno||*end||seconds<1||seconds>3590)return 2;
            hold_seconds=(unsigned)seconds;
        }
        if(!realpath(argv[2],fw_root))return 2;
        if(resident){int background=fw_background();if(background<=0)return background<0?1:0;}
        return fw_system_server(strcmp(argv[1],"--system-server")!=0,query,network,storage,media,keystore,app,hold_seconds,resident);
    }
    fprintf(stderr,"Usage: %s --prepare | --run BUNDLE | --system-server BUNDLE | --display-server BUNDLE | --query-server BUNDLE | --network-server BUNDLE | --storage-server BUNDLE | --media-server BUNDLE | --keystore-server BUNDLE | --app-server BUNDLE [HOLD_SECONDS=1..3590] | --app-session BUNDLE | --cleanup-stale-group BUNDLE DEAD_SUPERVISOR_PID\n",argv[0]);return 2;
}
