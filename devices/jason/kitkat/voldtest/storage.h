/* SPDX-License-Identifier: Apache-2.0 */
/* Diagnostic storage view: no physical block nodes or managed volumes. */
#ifndef JASON_VOLD_STORAGE_H
#define JASON_VOLD_STORAGE_H
#include <sys/system_properties.h>
#include <linux/capability.h>
#ifndef PR_CAPBSET_DROP
#define PR_CAPBSET_DROP 24
#define PR_CAPBSET_READ 23
#endif
#ifndef PR_SET_NO_NEW_PRIVS
#define PR_SET_NO_NEW_PRIVS 38
#endif
static int storage_data_created,storage_data_mounted;

static int storage_drop_caps(void)
{
    const int caps[]={CAP_SYS_ADMIN,CAP_SYS_RAWIO,CAP_SYS_MODULE,CAP_SYS_BOOT,CAP_MKNOD};
    struct __user_cap_header_struct header;struct __user_cap_data_struct data[2];
    unsigned i,mask=0;
    for(i=0;i<sizeof(caps)/sizeof(caps[0]);i++) {
        if(prctl(PR_CAPBSET_DROP,caps[i])||prctl(PR_CAPBSET_READ,caps[i])!=0)return -1;
        mask|=1U<<caps[i];
    }
    memset(&header,0,sizeof(header));header.version=_LINUX_CAPABILITY_VERSION_3;
    if(syscall(__NR_capget,&header,data))return -1;
    data[0].effective&=~mask;data[0].permitted&=~mask;data[0].inheritable&=~mask;
    if(syscall(__NR_capset,&header,data)||prctl(PR_SET_NO_NEW_PRIVS,1,0,0,0))return -1;
    return 0;
}

static int storage_empty(const char *path)
{
    DIR *d=opendir(path);struct dirent *e;int bad=0;
    if(!d)return -1;
    while((e=readdir(d)))if(strcmp(e->d_name,".")&&strcmp(e->d_name,"..")){bad=1;break;}
    closedir(d);return bad?-1:0;
}

static int storage_readonly(const char *path)
{
    return mount(NULL,path,NULL,MS_REMOUNT|MS_RDONLY|MS_NOSUID|MS_NODEV|MS_NOEXEC,NULL);
}

static int storage_prepare(void)
{
    const char *sysdirs[]={"/sys/block","/sys/class/block","/sys/dev/block"};
    const char *mntdirs[]={"/mnt/secure","/mnt/secure/asec","/mnt/asec","/mnt/obb"};
    char value[PROP_VALUE_MAX],from[PATH_MAX],line[512];struct stat st,source,bound;
    FILE *f;unsigned i,entries=0;
    if(__system_property_get("ro.hardware",value)<=0||strcmp(value,"qcom"))return -1;
    snprintf(from,sizeof(from),"%s/fstab.diagnostic",net_root);
    f=fopen(from,"r");if(!f)return -1;
    while(fgets(line,sizeof(line),f)) {
        char device[256],target[64],kind[32],flags[64],manager[64],extra[2];
        if(line[0]=='#'||line[0]=='\n')continue;
        if(sscanf(line,"%255s %63s %31s %63s %63s %1s",device,target,kind,flags,manager,extra)!=5||
                strcmp(device,"/dev/block/platform/soc/c0c4000.sdhci/by-name/system")||
                strcmp(target,"/system")||strcmp(kind,"ext4")||
                strcmp(flags,"ro,barrier=1,discard")||strcmp(manager,"wait")) {fclose(f);return -1;}
        entries++;
    }
    if(ferror(f)||fclose(f)||entries!=1)return -1;
    if(stat(from,&source)||mount(from,"/fstab.qcom",NULL,MS_BIND,NULL)||
            mount(NULL,"/fstab.qcom",NULL,MS_BIND|MS_REMOUNT|MS_RDONLY,NULL)||
            stat("/fstab.qcom",&bound)||source.st_dev!=bound.st_dev||source.st_ino!=bound.st_ino)return -1;
    for(i=0;i<sizeof(sysdirs)/sizeof(sysdirs[0]);i++)
        if(mount("tmpfs",sysdirs[i],"tmpfs",MS_RDONLY|MS_NOSUID|MS_NODEV|MS_NOEXEC,"mode=0555")||storage_empty(sysdirs[i]))return -1;
    if(mount("tmpfs","/dev/block","tmpfs",MS_NOSUID|MS_NODEV|MS_NOEXEC,"mode=0755")||
            mkdir("/dev/block/vold",0755)||storage_readonly("/dev/block")||storage_empty("/dev/block/vold"))return -1;
    if(mount("tmpfs","/mnt","tmpfs",MS_NOSUID|MS_NODEV|MS_NOEXEC,"mode=0755"))return -1;
    for(i=0;i<sizeof(mntdirs)/sizeof(mntdirs[0]);i++)if(mkdir(mntdirs[i],0755))return -1;
    if(storage_readonly("/mnt"))return -1;
    if(mkdir("/data/app-asec",0700)==0)storage_data_created=1;
    else if(errno!=EEXIST)return -1;
    if(lstat("/data/app-asec",&st)||!S_ISDIR(st.st_mode)||st.st_uid||st.st_gid||(st.st_mode&07777)!=0700)return -1;
    if(mount("tmpfs","/data/app-asec","tmpfs",MS_RDONLY|MS_NOSUID|MS_NODEV|MS_NOEXEC,"mode=0700"))return -1;
    storage_data_mounted=1;
    if(storage_empty("/data/app-asec")||storage_empty("/mnt/secure/asec")||
            net_copy("/proc/self/mountinfo","storage-mounts.txt")||
            net_copy("/fstab.qcom","storage-fstab.txt"))return -1;
    printf("PASS storage guards: readonly empty sysfs block views + nodev block directory + private empty ASEC/mnt; no vold-managed volume\n");
    return 0;
}

static int storage_cleanup(void)
{
    if(storage_data_mounted&&umount("/data/app-asec"))return -1;
    if(storage_data_created&&rmdir("/data/app-asec"))return -1;
    return 0;
}
#endif
