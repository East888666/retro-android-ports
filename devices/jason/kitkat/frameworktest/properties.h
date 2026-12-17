/* SPDX-License-Identifier: Apache-2.0 */
/* Diagnostic-only KitKat property store. No init actions or disk persistence. */
#define _REALLY_INCLUDE_SYS__SYSTEM_PROPERTIES_H_
#include <sys/_system_properties.h>

struct fw_prop {
    char name[PROP_NAME_MAX], value[PROP_VALUE_MAX];
    struct fw_prop *next;
};
static struct fw_prop *fw_props;
static int fw_prop_bad;

static void fw_prop_collect(const prop_info *pi,void *cookie)
{
    struct fw_prop *p=calloc(1,sizeof(*p));(void)cookie;
    if(!p){fw_prop_bad=1;return;}
    if(__system_property_read(pi,p->name,p->value)<0){free(p);fw_prop_bad=1;return;}
    p->next=fw_props;fw_props=p;
}

static void fw_prop_dump_one(const prop_info *pi,void *cookie)
{
    char name[PROP_NAME_MAX],value[PROP_VALUE_MAX];
    if(__system_property_read(pi,name,value)<0||fprintf((FILE*)cookie,"[%s]: [%s]\n",name,value)<0)fw_prop_bad=1;
}

static int fw_prop_dump(const char *leaf)
{
    char path[PATH_MAX];FILE *f;int bad;
    snprintf(path,sizeof(path),"%s/%s",fw_root,leaf);
    f=fopen(path,"wx");if(!f)return -1;
    fw_prop_bad=0;bad=__system_property_foreach(fw_prop_dump_one,f);
    if(fclose(f))bad=1;
    return bad||fw_prop_bad?-1:0;
}

static int fw_prop_update(const char *name,const char *value)
{
    const prop_info *pi=__system_property_find(name);
    if(pi)return __system_property_update((prop_info*)pi,value,strlen(value));
    return __system_property_add(name,strlen(name),value,strlen(value));
}

static int fw_prop_legal(const char *name)
{
    const char *p;
    if(!*name||*name=='.'||name[strlen(name)-1]=='.'||strstr(name,".."))return 0;
    for(p=name;*p;p++)if(!((*p>='a'&&*p<='z')||(*p>='A'&&*p<='Z')||
            (*p>='0'&&*p<='9')||*p=='.'||*p=='_'||*p=='-'))return 0;
    return 1;
}

static void fw_prop_loop(int listener)
{
    char path[PATH_MAX];int log;
    if(prctl(PR_SET_PDEATHSIG,SIGKILL)||getppid()==1)_exit(126);
    signal(SIGTERM,SIG_DFL);signal(SIGINT,SIG_DFL);signal(SIGHUP,SIG_DFL);
    snprintf(path,sizeof(path),"%s/property-service.log",fw_root);
    log=open(path,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);if(log<0)_exit(126);
    dup2(log,1);dup2(log,2);close(log);
    setvbuf(stdout,NULL,_IONBF,0);
    printf("PRIVATE property store; init triggers and persistence unavailable\n");
    for(;;) {
        int s=accept(listener,NULL,NULL),bad=0;struct ucred cr;socklen_t len=sizeof(cr);
        prop_msg msg;size_t got=0;int64_t deadline=now_ms()+1000;
        if(s<0){if(errno==EINTR)continue;_exit(1);}
        if(getsockopt(s,SOL_SOCKET,SO_PEERCRED,&cr,&len))bad=1;
        while(!bad&&got<sizeof(msg)) {
            struct pollfd poller;int r;ssize_t n;
            poller.fd=s;poller.events=POLLIN;poller.revents=0;
            r=poll(&poller,1,100);
            if(now_ms()>=deadline){bad=1;break;}
            if(r<0&&errno==EINTR)continue;
            if(r<0){bad=1;break;}if(!r)continue;
            n=recv(s,(char*)&msg+got,sizeof(msg)-got,0);
            if(n<=0){bad=1;break;}got+=(size_t)n;
        }
        if(!bad) {
            if(msg.cmd!=PROP_MSG_SETPROP||!memchr(msg.name,0,sizeof(msg.name))||
                    !memchr(msg.value,0,sizeof(msg.value)))bad=1;
        }
        if(!bad) {
            int allowed=(cr.uid==0||cr.uid==1000)&&fw_prop_legal(msg.name)&&
                strncmp(msg.name,"ctl.",4)&&strncmp(msg.name,"ro.",3)&&
                strncmp(msg.name,"selinux.",8)&&strcmp(msg.name,"sys.powerctl");
            int result=allowed?fw_prop_update(msg.name,msg.value):-1;
            if(!result&&!strncmp(msg.name,"net.",4)&&strcmp(msg.name,"net.change"))
                result=fw_prop_update("net.change",msg.name);
            printf("%s uid=%u pid=%ld %s=%s result=%d\n",allowed?"SET":"DENY",
                   cr.uid,(long)cr.pid,msg.name,msg.value,result);
            if(allowed&&result){close(s);_exit(1);}
        } else printf("DENY malformed property request\n");
        /* KitKat's protocol has no status reply: close only after mutation.
         * Callers must read back values; a close does not prove a SET passed. */
        close(s);
    }
}

static pid_t fw_prop_start(void)
{
    char path[PATH_MAX],value[PROP_VALUE_MAX];struct stat source,bound,global;
    struct sockaddr_un addr;unsigned count=0;int s;pid_t pid;
    if(stat(PROP_FILENAME,&global)||fw_prop_dump("properties-seed.txt")||
            __system_property_foreach(fw_prop_collect,NULL)||fw_prop_bad)return -1;
    snprintf(path,sizeof(path),"%s/private-properties",fw_root);
    if(__system_property_set_filename(path)||__system_property_area_init())return -1;
    while(fw_props){struct fw_prop *p=fw_props;fw_props=p->next;
        int r=__system_property_add(p->name,strlen(p->name),p->value,strlen(p->value));
        free(p);if(r)return -1;count++;}
    if(stat(path,&source)||(source.st_dev==global.st_dev&&source.st_ino==global.st_ino)||
            mount(path,PROP_FILENAME,NULL,MS_BIND,NULL)||
            mount(NULL,PROP_FILENAME,NULL,MS_BIND|MS_REMOUNT|MS_RDONLY,NULL)||
            stat(PROP_FILENAME,&bound)||source.st_dev!=bound.st_dev||source.st_ino!=bound.st_ino)return -1;
    unsetenv("ANDROID_PROPERTY_WORKSPACE");
    s=socket(AF_UNIX,SOCK_STREAM,0);if(s<0)return -1;
    memset(&addr,0,sizeof(addr));addr.sun_family=AF_UNIX;
    strcpy(addr.sun_path,"/dev/socket/property_service");
    if(bind(s,(struct sockaddr*)&addr,sizeof(addr))||chmod(addr.sun_path,0666)||listen(s,8)) {close(s);return -1;}
    pid=fork();if(!pid)fw_prop_loop(s);close(s);if(pid<0)return -1;
    printf("OWNED properties pid=%ld seeded=%u global_inode=%llu private_inode=%llu\n",
           (long)pid,count,(unsigned long long)global.st_ino,(unsigned long long)bound.st_ino);
    if(__system_property_set("debug.jason.private","isolated")||
            __system_property_get("debug.jason.private",value)<0||strcmp(value,"isolated")) {
        terminate_owned(&pid);return -1;
    }
    printf("PASS private property set/readback; no forwarding to global init\n");
    return pid;
}
