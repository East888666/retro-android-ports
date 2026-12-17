/* SPDX-License-Identifier: Apache-2.0 */
/* Test real KitKat netd only after proving a separate network namespace. */
#define main jason_binderprobe_main
#include "../bindertest/probe.c"
#undef main
#include "isolation.h"

#include "process.h"

static int net_run(const char *directory,int probe_only)
{
    struct sigaction sa;char path[PATH_MAX],number[24],key[64],proc[96];
    const char *names[]={"netd","dnsproxyd","mdns"};int fds[]={-1,-1,-1};
    const char *stage="namespace preparation";int i,round,ok=0;pid_t netd=-1,command=-1;
    setvbuf(stdout,NULL,_IONBF,0);
    if(!realpath(directory,net_root)||net_prepare()) {
        perror("FAIL network namespace preparation");return 1;
    }
    if(probe_only){printf("PASS netns probe: no netd or framework started\n");return 0;}
    memset(&sa,0,sizeof(sa));sa.sa_handler=stop_requested;sigemptyset(&sa.sa_mask);
    sigaction(SIGINT,&sa,NULL);sigaction(SIGTERM,&sa,NULL);sigaction(SIGHUP,&sa,NULL);sigaction(SIGPIPE,&sa,NULL);
    if(prctl(PR_SET_CHILD_SUBREAPER,1))return 1;
    stage="candidate executable bindings";
    if(net_bind("iptables")||net_bind("ip6tables")||net_bind("ip")||net_bind("tc"))goto cleanup;
    stage="inherited daemon sockets";
    for(i=0;i<3;i++) {
        fds[i]=net_socket(names[i],i==1?3003:1000);if(fds[i]<0)goto cleanup;
        snprintf(key,sizeof(key),"ANDROID_SOCKET_%s",names[i]);snprintf(number,sizeof(number),"%d",fds[i]);
        if(setenv(key,number,1))goto cleanup;
    }
    snprintf(path,sizeof(path),"%s/netd",net_root);
    {char *a[]={path,NULL};netd=net_launch(a,"netd.log",1);}
    for(i=0;i<3;i++) {
        close(fds[i]);fds[i]=-1;snprintf(key,sizeof(key),"ANDROID_SOCKET_%s",names[i]);unsetenv(key);
    }
    if(netd<0)goto cleanup;
    printf("OWNED netd supervisor=%ld netd=%ld\n",(long)getpid(),(long)netd);
    stage="real netd interface readiness";
    for(round=0;round<30&&!interrupted;round++) {
        char log[64];snprintf(log,sizeof(log),"interface-ready-%02d.txt",round);
        snprintf(path,sizeof(path),"%s/ndc",net_root);
        {char *a[]={path,"interface","list",NULL};command=net_launch(a,log,0);}
        if(command<0)goto cleanup;
        if(net_wait(&command,3000)&&command>0)goto cleanup;
        if(net_has(log,"200 0 Interface list completed"))break;
        if(!alive(&netd,"candidate netd"))goto cleanup;
        usleep(100000);
    }
    if(round==30||interrupted||!alive(&netd,"candidate netd"))goto cleanup;
    stage="bounded read-only daemon queries";
    for(round=0;round<3;round++) {
        char log[64];
        snprintf(log,sizeof(log),"interface-%d.txt",round);
        {char *a[]={path,"interface","list",NULL};command=net_launch(a,log,0);}
        if(command<0||net_wait(&command,3000)||!net_has(log,"110 0 lo")||
                !net_has(log,"200 0 Interface list completed"))goto cleanup;
        snprintf(log,sizeof(log),"forwarding-%d.txt",round);
        {char *a[]={path,"ipfwd","status",NULL};command=net_launch(a,log,0);}
        if(command<0||net_wait(&command,3000)||!net_has(log,"211 0 Forwarding disabled"))goto cleanup;
        snprintf(log,sizeof(log),"loopback-%d.txt",round);
        {char *a[]={path,"interface","getcfg","lo",NULL};command=net_launch(a,log,0);}
        if(command<0||net_wait(&command,3000)||!net_has(log,"213 0 ")||!alive(&netd,"candidate netd"))goto cleanup;
        printf("PASS real netd read-only queries round=%d\n",round);usleep(300000);
    }
    stage="namespace and loaded-library evidence";
    snprintf(number,sizeof(number),"%ld",(long)netd);
    snprintf(proc,sizeof(proc),"/proc/%ld/maps",(long)netd);if(net_copy(proc,"netd.maps"))goto cleanup;
    snprintf(proc,sizeof(proc),"/proc/%ld/status",(long)netd);if(net_copy(proc,"netd.status"))goto cleanup;
    if(net_ns(number,"netd-net.ns")||net_copy("/proc/net/dev","private-dev-after.txt")||
            net_copy("/proc/self/mountinfo","private-mounts-final.txt")||
            net_copy("/proc/net/unix","private-unix.txt")||
            net_copy("/proc/net/route","private-routes-after.txt")||
            net_copy("/proc/sys/net/ipv4/ip_forward","private-forwarding-after.txt")||
            net_copy("/proc/sys/net/ipv6/conf/default/accept_ra","private-default-accept-ra.txt")||
            net_copy("/proc/net/ip_tables_names","private-ip-tables.txt")||
            net_copy("/proc/net/ip6_tables_names","private-ip6-tables.txt"))goto cleanup;
    ok=1;
cleanup:
    if(!ok)fprintf(stderr,"FAIL netd stage=%s errno=%d (%s)\n",stage,errno,strerror(errno));
    for(i=0;i<3;i++)if(fds[i]>=0)close(fds[i]);
    terminate_owned(&command);
    if(net_reap())ok=0;
    printf("%s netd gate: owned children stopped; private network/mount namespaces end with supervisor\n",ok?"PASS":"FAIL");
    return ok?0:1;
}

int main(int argc,char **argv)
{
    if(argc==3&&(!strcmp(argv[1],"--netns-probe")||!strcmp(argv[1],"--run")))
        return net_run(argv[2],!strcmp(argv[1],"--netns-probe"));
    fprintf(stderr,"Usage: %s --netns-probe ABSOLUTE_BUNDLE_DIRECTORY | --run ABSOLUTE_BUNDLE_DIRECTORY\n",argv[0]);
    return 2;
}
