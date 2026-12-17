/* SPDX-License-Identifier: Apache-2.0 */
/* Bounded real-vold read-only protocol gate, before framework integration. */
#define main jason_binderprobe_main
#include "../bindertest/probe.c"
#undef main
#include "../netdtest/isolation.h"
#include "../netdtest/process.h"
#include "storage.h"

static int storage_run(const char *directory)
{
    struct sigaction sa;char path[PATH_MAX],value[32],pid[32],name[64];
    int fd=-1,ok=0,round;pid_t daemon=-1,command=-1;
    const char *stage="isolation";
    if(!realpath(directory,net_root)||net_prepare())return 1;
    memset(&sa,0,sizeof(sa));sa.sa_handler=stop_requested;sigemptyset(&sa.sa_mask);
    sigaction(SIGINT,&sa,NULL);sigaction(SIGTERM,&sa,NULL);sigaction(SIGHUP,&sa,NULL);sigaction(SIGPIPE,&sa,NULL);
    if(prctl(PR_SET_CHILD_SUBREAPER,1))return 1;
    stage="storage guards";if(storage_prepare())goto cleanup;
    stage="real vold startup";
    fd=net_socket("vold",1000);if(fd<0)goto cleanup;
    snprintf(value,sizeof(value),"%d",fd);if(setenv("ANDROID_SOCKET_vold",value,1))goto cleanup;
    snprintf(path,sizeof(path),"%s/vold",net_root);
    {char *args[]={path,NULL};daemon=net_launch_guarded(args,"vold.log",1,storage_drop_caps);}
    close(fd);fd=-1;unsetenv("ANDROID_SOCKET_vold");if(daemon<0)goto cleanup;
    printf("OWNED vold supervisor=%ld vold=%ld\n",(long)getpid(),(long)daemon);
    snprintf(path,sizeof(path),"%s/vdc",net_root);
    for(round=0;round<30&&!interrupted;round++) {
        snprintf(name,sizeof(name),"volume-ready-%02d.txt",round);
        {char *args[]={path,"volume","list",NULL};command=net_launch(args,name,0);}
        if(command<0)goto cleanup;
        if(net_wait(&command,3000)&&command>0)goto cleanup;
        if(net_has(name,"200 0 Volumes listed."))break;
        if(!alive(&daemon,"candidate vold"))goto cleanup;
        usleep(100000);
    }
    if(round==30||interrupted)goto cleanup;
    stage="real vold/ASEC read-only queries";
    for(round=0;round<3;round++) {
        snprintf(name,sizeof(name),"volume-%d.txt",round);
        {char *args[]={path,"volume","list",NULL};command=net_launch(args,name,0);}
        if(command<0||net_wait(&command,3000)||!net_has(name,"200 0 Volumes listed.")||net_has(name,"110 "))goto cleanup;
        snprintf(name,sizeof(name),"asec-%d.txt",round);
        {char *args[]={path,"asec","list",NULL};command=net_launch(args,name,0);}
        if(command<0||net_wait(&command,3000)||!net_has(name,"200 0 asec operation succeeded")||
                net_has(name,"111 ")||net_has(name,"400 ")||!alive(&daemon,"candidate vold"))goto cleanup;
        printf("PASS real vold volume/asec queries round=%d (empty diagnostic inventories)\n",round);usleep(300000);
    }
    snprintf(pid,sizeof(pid),"%ld",(long)daemon);
    snprintf(path,sizeof(path),"/proc/%ld/maps",(long)daemon);
    if(net_copy(path,"vold.maps"))goto cleanup;
    snprintf(path,sizeof(path),"/proc/%ld/status",(long)daemon);
    if(net_copy(path,"vold.status")||net_ns(pid,"vold-net.ns")||
            net_copy("/proc/self/mountinfo","storage-mounts-final.txt")||
            net_copy("/proc/net/unix","private-unix.txt")||storage_empty("/sys/block")||
            storage_empty("/dev/block/vold")||storage_empty("/data/app-asec")||storage_empty("/mnt/secure/asec"))goto cleanup;
    printf("PASS private storage inventories remain empty after real vold\n");ok=1;
cleanup:
    if(!ok)fprintf(stderr,"FAIL vold stage=%s errno=%d (%s)\n",stage,errno,strerror(errno));
    terminate_owned(&command);terminate_owned(&daemon);
    if(fd>=0)close(fd);
    if(net_reap_named("vold")||storage_cleanup())ok=0;
    printf("%s vold gate: real daemon stopped; private storage/network mounts dropped on exit\n",ok?"PASS":"FAIL");
    return ok?0:1;
}

int main(int argc,char **argv)
{
    setvbuf(stdout,NULL,_IONBF,0);setvbuf(stderr,NULL,_IONBF,0);
    if(argc==3&&!strcmp(argv[1],"--run"))return storage_run(argv[2]);
    fprintf(stderr,"Usage: %s --run ABSOLUTE_BUNDLE_DIRECTORY\n",argv[0]);return 2;
}
