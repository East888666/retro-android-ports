/* SPDX-License-Identifier: Apache-2.0 */
/* Shared real-netd namespace and socket guards; include after Binder primitives. */
#ifndef JASON_NET_ISOLATION_H
#define JASON_NET_ISOLATION_H
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/statfs.h>
#include <sys/un.h>
#ifndef CLONE_NEWNET
#define CLONE_NEWNET 0x40000000
#endif
#ifndef PR_SET_CHILD_SUBREAPER
#define PR_SET_CHILD_SUBREAPER 36
#endif

static char net_root[PATH_MAX];

static int net_copy(const char *source,const char *name)
{
    char path[PATH_MAX],buf[4096];ssize_t n;int in,out,bad=0;
    snprintf(path,sizeof(path),"%s/%s",net_root,name);
    in=open(source,O_RDONLY|O_CLOEXEC);if(in<0)return -1;
    out=open(path,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);
    if(out<0){close(in);return -1;}
    while((n=read(in,buf,sizeof(buf)))>0)if(write(out,buf,n)!=n){bad=1;break;}
    if(n<0)bad=1;close(in);if(close(out))bad=1;return bad?-1:0;
}

static int net_ns(const char *who,const char *name)
{
    char path[128],link[128],out[PATH_MAX];ssize_t n;int fd,bad;
    snprintf(path,sizeof(path),"/proc/%s/ns/net",who);
    n=readlink(path,link,sizeof(link)-1);if(n<0)return -1;
    link[n++]='\n';snprintf(out,sizeof(out),"%s/%s",net_root,name);
    fd=open(out,O_WRONLY|O_CREAT|O_EXCL|O_CLOEXEC,0600);if(fd<0)return -1;
    bad=write(fd,link,n)!=n;if(close(fd))bad=1;return bad?-1:0;
}

/* These ioctls/iptables can only run after all namespace checks pass. */
static int net_prepare(void)
{
    struct stat self,init;struct statfs fs;FILE *f;char line[512];int lo=0;
    DIR *d;struct dirent *e;
    if(geteuid()!=0||statfs("/data",&fs)||(unsigned long)fs.f_type!=0x01021994UL) {
        fprintf(stderr,"REFUSE root and tmpfs /data required\n");return -1;
    }
    if(net_ns("1","init-net.ns"))return -1;
    if(syscall(__NR_unshare,CLONE_NEWNS|CLONE_NEWNET)||
            mount(NULL,"/",NULL,MS_REC|MS_PRIVATE,NULL)) {
        perror("FAIL private mount/network namespaces");return -1;
    }
    if(stat("/proc/1/ns/net",&init)||stat("/proc/self/ns/net",&self)||
            self.st_ino==init.st_ino||net_ns("self","private-net.ns"))return -1;
    if(stat("/proc/1/ns/mnt",&init)||stat("/proc/self/ns/mnt",&self)||self.st_ino==init.st_ino)return -1;
    /* Re-mount sysfs in this net namespace. Never chmod its shared inodes. */
    if(mount("sysfs","/sys","sysfs",MS_RDONLY|MS_NOSUID|MS_NODEV|MS_NOEXEC,NULL))return -1;
    if(net_copy("/proc/self/mountinfo","private-mounts-initial.txt")||
            net_copy("/proc/net/dev","private-dev-initial.txt"))return -1;
    d=opendir("/sys/class/net");if(!d)return -1;
    while((e=readdir(d))) {
        char entry[PATH_MAX];struct stat st;
        if(e->d_name[0]=='.')continue;
        snprintf(entry,sizeof(entry),"/sys/class/net/%s",e->d_name);
        if(lstat(entry,&st)){closedir(d);return -1;}
        if(!strcmp(e->d_name,"bonding_masters")&&S_ISREG(st.st_mode))continue;
        printf("PRIVATE interface=%s\n",e->d_name);
        /* sit0 is the kernel's per-net tunnel device, not target hardware. */
        if(strcmp(e->d_name,"lo")&&strcmp(e->d_name,"sit0")&&strcmp(e->d_name,"ip6tnl0")) {
            closedir(d);fprintf(stderr,"REFUSE unexpected private interface\n");return -1;
        }
        if(!strcmp(e->d_name,"lo"))lo=1;
    }
    closedir(d);if(!lo)return -1;
    f=fopen("/proc/net/dev","r");if(!f)return -1;
    while(fgets(line,sizeof(line),f)) {
        char name[64],*colon=strchr(line,':');if(!colon)continue;
        *colon=0;if(sscanf(line," %63s",name)!=1||
                (strcmp(name,"lo")&&strcmp(name,"sit0")&&strcmp(name,"ip6tnl0"))) {
            fclose(f);fprintf(stderr,"REFUSE unexpected /proc network device\n");return -1;
        }
    }
    fclose(f);
    if(mount("tmpfs","/dev/socket","tmpfs",MS_NOSUID|MS_NODEV|MS_NOEXEC,"mode=0755"))return -1;
    /* No property-service forwarding: even ctl.start cannot reach global init.
     * The read-only property area is still inherited for normal property_get. */
    if(!access("/dev/socket/property_service",F_OK)){fprintf(stderr,"FAIL exposed property socket\n");return -1;}
    if(!access("/system/bin/oem-iptables-init.sh",F_OK)) {
        fprintf(stderr,"REFUSE unaudited OEM iptables hook\n");return -1;
    }
    /* xt_qtaguid has shared accounting on some downstream kernels. */
    if(!access("/proc/net/xt_qtaguid",F_OK)) {
        if(mount("tmpfs","/proc/net/xt_qtaguid","tmpfs",
                MS_RDONLY|MS_NOSUID|MS_NODEV|MS_NOEXEC,"mode=0555"))return -1;
        printf("QTAGUID private readonly mask\n");
    } else {
        if(errno!=ENOENT)return -1;
        printf("QTAGUID absent in private network namespace\n");
    }
    if(net_copy("/proc/self/mountinfo","private-mounts.txt")||
            net_copy("/proc/net/dev","private-dev-before.txt")||
            net_copy("/proc/net/route","private-routes-before.txt")||
            net_copy("/proc/sys/net/ipv6/conf/default/accept_ra","private-default-accept-ra-before.txt")||
            net_copy("/proc/sys/net/ipv4/ip_forward","private-forwarding-before.txt"))return -1;
    printf("PASS isolated mount/network namespaces; readonly sysfs; private sockets; property forwarding disabled\n");
    return 0;
}

static inline int net_bind(const char *name)
{
    char from[PATH_MAX],to[128];struct stat source,bound;
    snprintf(from,sizeof(from),"%s/%s",net_root,name);snprintf(to,sizeof(to),"/system/bin/%s",name);
    if(stat(from,&source)||!S_ISREG(source.st_mode)||mount(from,to,NULL,MS_BIND,NULL)||
            mount(NULL,to,NULL,MS_BIND|MS_REMOUNT|MS_RDONLY,NULL)||stat(to,&bound)||
            source.st_dev!=bound.st_dev||source.st_ino!=bound.st_ino)return -1;
    printf("BIND readonly candidate %s\n",to);return 0;
}

static int net_socket(const char *name,gid_t group)
{
    struct sockaddr_un a;int s=socket(AF_UNIX,SOCK_STREAM,0);if(s<0)return -1;
    memset(&a,0,sizeof(a));a.sun_family=AF_UNIX;
    snprintf(a.sun_path,sizeof(a.sun_path),"/dev/socket/%s",name);
    if(bind(s,(struct sockaddr*)&a,sizeof(a))||chmod(a.sun_path,0660)||chown(a.sun_path,0,group)) {
        close(s);return -1;
    }
    return s;
}

#endif
