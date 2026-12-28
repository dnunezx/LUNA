// Explicit PS1 playlists, discovery and complete-image measurements for LUNA.
#include "luna_psxcore_discset.h"
#include "luna_psx_storage.h"
#include "psxcore_cue.h"
#include "luna_psxcore_library.h"
#include "psxcore_boot.h"
#include "psxcore_hash.h"
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define PLAYLIST_BYTES 8192u
int lunaPsxPlaylistFilename(const char *path) {
    size_t n=path?strlen(path):0;
    return n>4 && !strcasecmp(path+n-4,".m3u");
}
static void digestText(const unsigned char *digest, unsigned count, char *out) {
    for(unsigned i=0;i<count;++i)snprintf(out+2*i,3,"%02x",digest[i]);
}
// A playlist cannot name another device. Resolve dot components before applying
// PSXCore's path policy, never allowing a traversal above the volume root.
static const char *resolve(const char *base,const char *line,char out[256]) {
    char joined[768];
    const char *slash=strrchr(base,'/');
    if(!slash || strchr(line,':'))return "Disc paths must stay on the playlist's drive.";
    int absolute=line[0]=='/' || line[0]=='\\';
    int n=snprintf(joined,sizeof(joined),"%.*s%s",absolute?0:(int)(slash-base+1),base,line);
    if(n<0 || (size_t)n>=sizeof(joined))return "A disc path is too long.";
    for(char *p=joined;*p;++p)if(*p=='\\')*p='/';
    size_t used=0;out[0]=0;
    for(char *p=joined;*p;) {
        while(*p=='/')++p;
        if(!*p)break;
        char *end=strchr(p,'/');size_t length=end?(size_t)(end-p):strlen(p);
        if(length==1 && p[0]=='.') {p+=length;continue;}
        if(length==2 && !memcmp(p,"..",2)) {
            char *previous=strrchr(out,'/');if(!previous)return "A disc path leaves the drive root.";
            // The complete fixed-width path goes into the disc descriptor.
            // Discard every byte of a popped component, including its slash.
            memset(previous,0,used-(size_t)(previous-out));
            used=(size_t)(previous-out);p+=length;continue;
        }
        if(used+1+length>=256)return "A disc path is too long.";
        out[used++]='/';memcpy(out+used,p,length);used+=length;out[used]=0;p+=length;
    }
    return np_file_image_path_valid(out,256)?NULL:"The playlist contains an unsupported disc path.";
}
const char *lunaPsxPlaylistParse(const void *text,size_t bytes,const char *path,TargetDiscSet *out) {
    if(!text || !out || !path || !np_file_path_valid(path,256,1) || !lunaPsxPlaylistFilename(path))
        return "The playlist path is invalid.";
    memset(out,0,sizeof(*out));
    if(!bytes || bytes>PLAYLIST_BYTES || memchr(text,0,bytes))return "The playlist is empty, too large or contains NUL bytes.";
    const unsigned char *data=text;size_t p=bytes>=3 && !memcmp(data,"\xef\xbb\xbf",3)?3:0;
    while(p<bytes) {
        size_t start=p;while(p<bytes && data[p]!='\n' && data[p]!='\r')++p;
        size_t end=p;while(p<bytes && (data[p]=='\n' || data[p]=='\r'))++p;
        while(start<end && (data[start]==' ' || data[start]=='\t'))++start;
        while(end>start && (data[end-1]==' ' || data[end-1]=='\t'))--end;
        if(start==end)continue;
        size_t length=end-start;
        if(data[start]=='#') {
            static const char marker[]="#LUNA-ID ";
            if(length>=sizeof(marker)-1 && !memcmp(data+start,marker,sizeof(marker)-1)) {
                if(out->key[0] || length!=sizeof(marker)-1+32)return "The playlist has an invalid LUNA identity.";
                for(unsigned i=0;i<32;++i) {
                    unsigned char c=data[start+sizeof(marker)-1+i];
                    if(c>='A' && c<='F')c+=32;
                    if(!((c>='0' && c<='9') || (c>='a' && c<='f')))return "The playlist has an invalid LUNA identity.";
                    out->key[i]=(char)c;
                }
            }
            continue;
        }
        if(out->count==LUNA_DISC_LIMIT)return "PSXCore supports at most four discs in a set.";
        if(length>=512)return "A playlist line is too long.";
        char line[512];memcpy(line,data+start,length);line[length]=0;
        const char *error=resolve(path,line,out->paths[out->count]);if(error)return error;
        for(unsigned i=0;i<out->count;++i)if(!strcasecmp(out->paths[i],out->paths[out->count]))
            return "The playlist contains the same disc path twice.";
        ++out->count;
    }
    if(out->count<2)return "A disc set needs two to four VCD or CUE images.";
    if(!out->key[0]) {
        char identity[256];size_t n=strlen(path);
        for(size_t i=0;i<=n;++i)identity[i]=path[i]>='A' && path[i]<='Z'?path[i]+32:path[i];
        unsigned char hash[32];np_boot_sha256(identity,n+1,hash);digestText(hash,16,out->key);
    }
    return NULL;
}
static const char *readPlaylist(const char *path,TargetDiscSet *out,int *incomplete) {
    unsigned root=lunaPsxRootLength(path);
    if(!root || path[root]!='/')return "The playlist path is invalid.";
    // An unreadable playlist can own images anywhere on this drive. Avoid
    // silently replacing a saved order with a guess during this scan.
    FILE *file=fopen(path,"rb");
    if(!file){*incomplete=1;return "Cannot open the disc playlist.";}
    unsigned char *text=malloc(PLAYLIST_BYTES+1);
    if(!text){*incomplete=1;fclose(file);return "Not enough memory for the playlist.";}
    long size=fseek(file,0,SEEK_END)?-1:ftell(file);
    int bad=size<0 || fseek(file,0,SEEK_SET);
    size_t want=bad?0:(size>(long)PLAYLIST_BYTES?PLAYLIST_BYTES+1:(size_t)size);
    size_t n=fread(text,1,want,file);
    bad=bad || n!=want || ferror(file) || fseek(file,0,SEEK_END) || ftell(file)!=size;
    int closed=fclose(file);
    if(bad || closed)*incomplete=1;
    const char *error=bad || closed?"Cannot read the disc playlist.":lunaPsxPlaylistParse(text,n,path+root,out);
    free(text);return error;
}
const char *lunaPsxPlaylistRead(const char *path,TargetDiscSet *out) {
    int incomplete=0;
    return readPlaylist(path,out,&incomplete);
}
static int memberPath(const Target *target,unsigned disc,char out[264]) {
    unsigned root=target?lunaPsxRootLength(target->fullPath):0;
    if(!root || !target->discs || disc>=target->discs->count)return 0;
    int n=snprintf(out,264,"%.*s%s",(int)root,target->fullPath,target->discs->paths[disc]);
    return n>0 && n<264;
}
static int sameVolume(const Target *a,const Target *b) {
    unsigned root=lunaPsxRootLength(a->fullPath);
    return root && a->device==b->device && !strncmp(a->fullPath,b->fullPath,root);
}
static const char *discRelative(const Target *t) {
    return t->fullPath+lunaPsxRootLength(t->fullPath);
}

// findISO groups one device at a time. Borrow only playlist storage, which
// remains alive when the matching loose images are removed from the list.
typedef struct {
    TargetDiscSet *set;
    const char *path; // NULL denotes the playlist identity.
} PlaylistClaim;

static int compareClaims(const void *left,const void *right) {
    const PlaylistClaim *a=left,*b=right;
    if(!a->path && !b->path)return strcmp(a->set->key,b->set->key);
    if(!a->path || !b->path)return a->path?1:-1;
    return strcasecmp(a->path,b->path);
}

static void playlistConflict(TargetDiscSet *a,TargetDiscSet *b) {
    const char *error="Two playlists claim the same discs or LUNA identity. Keep one set.";
    snprintf(a->error,sizeof(a->error),"%s",error);
    snprintf(b->error,sizeof(b->error),"%s",error);
}

static size_t indexPlaylistMembers(TargetList *targets,PlaylistClaim *claims) {
    size_t count=0;
    for(Target *t=targets->first;t;t=t->next) {
        TargetDiscSet *set=t->discs;
        if(!set || !set->key[0])continue;
        claims[count++]=(PlaylistClaim){set,NULL};
        for(unsigned i=0;i<set->count;++i)claims[count++]=(PlaylistClaim){set,set->paths[i]};
    }
    qsort(claims,count,sizeof(*claims),compareClaims);
    // Even a broken set can conflict with another set. Mark every owner of
    // duplicate keys or paths before deciding which images may be hidden.
    for(size_t i=1;i<count;++i)
        if(!compareClaims(&claims[i-1],&claims[i]))
            playlistConflict(claims[i-1].set,claims[i].set);
    size_t members=0;
    for(size_t i=0;i<count;++i)
        if(claims[i].path && !claims[i].set->error[0])claims[members++]=claims[i];
    return members;
}

static int playlistContains(const PlaylistClaim *members,size_t count,const char *path) {
    const PlaylistClaim key={NULL,path};
    return bsearch(&key,members,count,sizeof(*members),compareClaims)!=NULL;
}

// Keep the original grouping behavior if a large temporary index cannot fit.
static void groupWithoutIndex(TargetList *targets) {
    for(Target *a=targets->first;a;a=a->next)if(a->discs && a->discs->key[0])
        for(Target *b=a->next;b;b=b->next)if(b->discs && b->discs->key[0] && sameVolume(a,b)) {
            int conflict=!strcmp(a->discs->key,b->discs->key);
            for(unsigned i=0;i<a->discs->count && !conflict;++i)
                for(unsigned j=0;j<b->discs->count;++j)
                    if(!strcasecmp(a->discs->paths[i],b->discs->paths[j]))conflict=1;
            if(conflict)playlistConflict(a->discs,b->discs);
        }
    for(Target *g=targets->first;g;g=g->next)if(g->discs && !g->discs->error[0])
        for(Target *t=targets->first;t;) {
            int hide=0;
            if(t->platform==TARGET_PS1 && !t->discs && sameVolume(t,g))
                for(unsigned i=0;i<g->discs->count;++i)
                    if(!strcasecmp(discRelative(t),g->discs->paths[i]))hide=1;
            t=hide?freeTarget(targets,t):t->next;
        }
}

const char *lunaPsxGameIdentity(const Target *target,char out[256]) {
    if(!target || !lunaPsxRootLength(target->fullPath))return "The game path is invalid.";
    if(target->discs) {
        if(strlen(target->discs->key)!=32)return "The disc set has no valid identity. Rescan the library.";
        snprintf(out,256,"/LUNA/PS1SETS/%s.m3u",target->discs->key);
    } else {
        const char *path=discRelative(target);
        if(!np_file_image_path_valid(path,LUNA_DISC_PATH_BYTES))return "The game path is invalid.";
        snprintf(out,256,"%s",path);
    }
    return NULL;
}
// findISO groups a fresh, per-device list after processTitleID and before
// storageRefresh merges any old entries. Only reuse a successful exact match
// from this pass. Missing or unreadable images still get a direct read.
static const char *scannedDiscInfo(const TargetList *targets,const Target *playlist,
                                   unsigned disc) {
    char path[264];
    if(!memberPath(playlist,disc,path))return "disc-path";
    char *serial=playlist->discs->serials[disc];
    for(const Target *image=targets->first;image;image=image->next) {
        if(image->device!=playlist->device || image->platform!=TARGET_PS1 ||
           image->discs || !image->id || strcmp(image->fullPath,path))continue;
        if(strlen(image->id)!=11)break;
        memcpy(serial,image->id,12);
        return NULL;
    }
    return lunaPsxDiscInfo(path,serial);
}

// Follow the playlist convention of case-insensitive paths without the
// transient volume prefix. Separate the hash domain from explicit playlists.
static void automaticKey(TargetDiscSet *set) {
    static const char domain[]="LUNA automatic CUE set v1";
    NpSha256 sha;unsigned char hash[32];
    np_sha256_init(&sha);
    np_sha256_update(&sha,domain,sizeof(domain));
    for(unsigned i=0;i<set->count;++i) {
        const char *p=set->paths[i];
        char path[LUNA_DISC_PATH_BYTES];
        size_t n=strlen(p);
        for(size_t j=0;j<=n;++j)path[j]=p[j]>='A' && p[j]<='Z'?p[j]+32:p[j];
        np_sha256_update(&sha,path,n+1);
    }
    np_sha256_final(&sha,hash);
    digestText(hash,16,set->key);
}

// Parse explicit disc labels only. Keep the directory, region, edition and
// any other title text in the match. Never guess from a trailing game number.
typedef struct {
    unsigned number,total;
} DiscLabel;

static int separator(char c) {
    return c==' ' || c=='-' || c=='_' || c=='.';
}

static unsigned labelNumber(const char **cursor) {
    const char *p=*cursor;
    unsigned n=0;
    while(*p>='0' && *p<='9') {
        if(n<=LUNA_DISC_LIMIT)n=10*n+(unsigned)(*p-'0');
        ++p;
    }
    *cursor=p;
    return n;
}

// A label can be bracketed inside the title, or a delimited suffix.
// Keep out-of-range positions in the candidate list to veto partial sets.
static int stripLabel(char *name,DiscLabel *label) {
    char *start=NULL;
    const char *after=NULL;
    for(char *p=name;*p;++p) {
        char close=*p=='('?')':*p=='['?']':0;
        if(!close && p!=name && !separator(p[-1]))continue;
        const char *q=p+(close!=0);
        if(!strncasecmp(q,"disc",4) || !strncasecmp(q,"disk",4))q+=4;
        else if(!strncasecmp(q,"cd",2))q+=2;
        else continue;
        while(separator(*q))++q;
        const char *digits=q;
        unsigned number=labelNumber(&q),total=0;
        if(q==digits)continue;
        while(*q==' ')++q;
        if(!strncasecmp(q,"of",2)) {
            q+=2;
            while(*q==' ')++q;
            total=labelNumber(&q);
            if(!total)return -1;
        }
        if(*q!=close) {
            if(close)return -1;
            continue;
        }
        if(start)return -1;
        start=p;
        after=q+(close!=0);
        label->number=number;
        label->total=total;
        if(close)p=(char *)q;
    }
    if(!start)return 0;
    while(start>name && separator(start[-1]))--start;
    while(separator(*after))++after;
    if(start!=name && *after)*start++=' ';
    memmove(start,after,strlen(after)+1);
    return 1;
}

// Bare disc labels need a title folder below the library root.
static int titleFolder(const char *path) {
    return *path && strchr(path+1,'/') && strcasecmp(path,"/EMBER/games");
}

static int discLabel(const char *path,char key[256],DiscLabel *label) {
    if(!np_file_image_path_valid(path,LUNA_DISC_PATH_BYTES))return 0;
    strcpy(key,path);
    key[strlen(key)-4]=0;
    char *file=strrchr(key,'/')+1;
    int marked=stripLabel(file,label);
    if(marked<0)return 0;
    if(file==key+1)return marked && *file;
    char *slash=file-1;
    *slash=0;
    char *parent=strrchr(key,'/')+1;
    DiscLabel folder;
    int nested=stripLabel(parent,&folder);
    if(nested<0)return 0;
    if(nested) {
        // Per-disc folders often repeat the image label. Require agreement
        // and preserve an explicit set size from either component.
        if(marked) {
            if(folder.number!=label->number ||
               (folder.total && label->total && folder.total!=label->total))return 0;
            if(!folder.total)folder.total=label->total;
            if(!*parent && !*file) {
                parent[-1]=0;
                if(!titleFolder(key))return 0;
                parent[-1]='/';
            }
        }
        // /Game/Disc 2/image.cue => /Game//image. Retain the common stem.
        *label=folder;
        char *end=parent+strlen(parent);
        *end++='/';
        memmove(end,file,strlen(file)+1);
        return 1;
    }
    if(!marked)return 0;
    if(!*file && !titleFolder(key))return 0;
    *slash='/';
    return 1;
}

// Serial numbers identify individual images. Only use common territory
// prefixes to reject obvious conflicts, never to derive the disc order.
static char territory(const char *id) {
    if(!strncmp(id,"SLUS",4) || !strncmp(id,"SCUS",4))return 'U';
    if(!strncmp(id,"SLES",4) || !strncmp(id,"SCES",4))return 'E';
    if(!strncmp(id,"SLPS",4) || !strncmp(id,"SLPM",4) || !strncmp(id,"SCPS",4))return 'J';
    return 0;
}

static int validOrder(const TargetDiscSet *set,char key[256]) {
    if(set->count<2 || set->count>LUNA_DISC_LIMIT)return 0;
    char region=0;
    for(unsigned i=0;i<set->count;++i) {
        DiscLabel label;
        char candidate[256];
        if(!discLabel(set->paths[i],candidate,&label) || label.number!=i+1 ||
           (label.total && label.total!=set->count))return 0;
        if(!i)strcpy(key,candidate);
        else if(strcasecmp(key,candidate))return 0;
        char next=territory(set->serials[i]);
        if(region && next && region!=next)return 0;
        if(next)region=next;
    }
    return 1;
}

static const char *automaticSetCheck(const Target *target,TargetDiscSet *out) {
    const char *changed="The detected disc set changed. Rescan the library.";
    const TargetDiscSet *set=target?target->discs:NULL;
    char key[256];
    if(!out || !set || !set->automatic || !lunaPsxRootLength(target->fullPath) ||
       !validOrder(set,key))return changed;
    *out=*set;
    for(unsigned i=0;i<set->count;++i) {
        char path[264];
        if(!memberPath(target,i,path) || (!i && strcmp(target->fullPath,path)))return changed;
        const char *error=lunaPsxDiscInfo(path,out->serials[i]);
        if(error)return error;
        if(strcmp(out->serials[i],set->serials[i]))return changed;
    }
    automaticKey(out);
    return memcmp(out->key,set->key,sizeof(out->key))?changed:NULL;
}

typedef struct {
    Target *target;
    char *key;
    unsigned number;
} DiscCandidate;

static int compareGames(const void *a,const void *b) {
    const DiscCandidate *x=a,*y=b;
    uintptr_t left=(uintptr_t)x->target->device,right=(uintptr_t)y->target->device;
    if(left!=right)return left<right?-1:1;
    int volume=strncmp(x->target->fullPath,y->target->fullPath,lunaPsxRootLength(x->target->fullPath));
    return volume?volume:strcasecmp(x->key,y->key);
}

static int groupGame(const TargetList *saved,DiscCandidate *members,unsigned count) {
    if(count<2 || count>LUNA_DISC_LIMIT)return 0;
    TargetDiscSet set={.count=count,.automatic=1};
    Target *first=NULL;
    for(unsigned i=0;i<count;++i) {
        unsigned n=members[i].number;
        Target *t=members[i].target;
        if(!n || n>count || set.paths[n-1][0])return 0;
        if(n==1)first=t;
        strcpy(set.paths[n-1],discRelative(t));
        strcpy(set.serials[n-1],t->id);
    }
    char key[256];
    if(!first || !validOrder(&set,key))return 0;
    automaticKey(&set);
    // Even an incomplete saved playlist owns its declared paths.
    for(Target *t=saved?saved->first:NULL;t;t=t->next)if(t->discs && !t->discs->automatic && sameVolume(first,t)) {
        if(!strcmp(t->discs->key,set.key))return 0;
        for(unsigned i=0;i<count;++i)
            for(unsigned j=0;j<t->discs->count;++j)
                if(!strcasecmp(set.paths[i],t->discs->paths[j]))return 0;
    }
    size_t length=strlen(key);
    while(length && key[length-1]=='/')key[--length]=0;
    if(!length)return 0;
    char *name=strdup(strrchr(key,'/')+1);
    if(!name)return -ENOMEM;
    first->discs=malloc(sizeof(set));
    if(!first->discs){free(name);return -ENOMEM;}
    *first->discs=set;
    free(first->name);
    first->name=name;
    return 0;
}

static int groupImages(TargetList *targets,int hasSaved) {
    if(targets->total<2)return 0;
    DiscCandidate *items=calloc(targets->total,sizeof(*items));
    if(!items)return -ENOMEM;
    unsigned count=0;
    int result=0;
    for(Target *t=targets->first;t;t=t->next) {
        DiscLabel label;
        char key[256];
        if(t->platform!=TARGET_PS1 || t->discs || !t->id || strlen(t->id)!=11 ||
           !lunaPsxRootLength(t->fullPath) || !discLabel(discRelative(t),key,&label))continue;
        char *copy=strdup(key);
        if(!copy){result=-ENOMEM;break;}
        items[count++]=(DiscCandidate){t,copy,label.number};
    }
    if(!result)qsort(items,count,sizeof(*items),compareGames);
    for(unsigned i=0;!result && i<count;) {
        unsigned end=i+1;
        while(end<count && !compareGames(&items[i],&items[end]))++end;
        result=groupGame(hasSaved?targets:NULL,items+i,end-i);
        i=end;
    }
    for(unsigned i=0;i<count;++i)free(items[i].key);
    free(items);
    return result;
}

int lunaPsxGroupTargets(TargetList *targets,int allowAuto) {
    // Saved order wins. Check even a broken playlist before accepting an
    // automatic set, then index both kinds together before hiding members.
    int hasSaved=0,incomplete=0;
    for(Target *t=targets->first;t;t=t->next)if(t->discs && !t->discs->automatic) {
        hasSaved=1;
        const char *error=readPlaylist(t->fullPath,t->discs,&incomplete);
        if(error)snprintf(t->discs->error,sizeof(t->discs->error),"%s",error);
        for(unsigned i=0;!error && i<t->discs->count;++i) {
            error=scannedDiscInfo(targets,t,i);
            if(error)snprintf(t->discs->error,sizeof(t->discs->error),"Disc %u is missing, unreadable or invalid (%s).",i+1,error);
        }
        free(t->id);
        t->id=strdup(t->discs->serials[0][0]?t->discs->serials[0]:"PSXSET");
        if(!t->id)return -ENOMEM;
    }
    int result=allowAuto && !incomplete?groupImages(targets,hasSaved):0;
    if(result)return result;
    size_t claimCount=0;
    for(Target *t=targets->first;t;t=t->next) {
        // The index assumes one volume. Keep mixed lists isolated as well.
        if(!sameVolume(targets->first,t)){groupWithoutIndex(targets);return 0;}
        if(t->discs && t->discs->key[0])claimCount+=1+t->discs->count;
    }
    if(!claimCount)return 0;
    PlaylistClaim small[4*(1+LUNA_DISC_LIMIT)];
    PlaylistClaim *claims=small;
    if(claimCount>sizeof(small)/sizeof(*small)) {
        claims=malloc(claimCount*sizeof(*claims));
        if(!claims) { groupWithoutIndex(targets);return 0; }
    }
    size_t members=indexPlaylistMembers(targets,claims);
    for(Target *t=targets->first;members && t;) {
        int hide=t->platform==TARGET_PS1 && !t->discs && playlistContains(claims,members,discRelative(t));
        t=hide?freeTarget(targets,t):t->next;
    }
    if(claims!=small)free(claims);
    return 0;
}
static int sameFile(const struct stat *a,const struct stat *b) {
    return S_ISREG(b->st_mode) && a->st_size==b->st_size && a->st_mtime==b->st_mtime;
}

// A CUE's text and backing sizes determine the runtime identity. The full
// fingerprint below instead describes every byte visible to the virtual drive.
typedef struct {
    NpCue cue;
    const char *ioError;
    time_t modified[NP_CUE_TRACK_LIMIT];
} CueMeasurement;

static int checkBacking(CueMeasurement *m,int recheck) {
    const NpCue *cue=&m->cue;
    for(unsigned i=0;i<cue->files;++i) {
        char path[NP_CUE_PATH_BYTES];
        struct stat info;
        int n=snprintf(path,sizeof(path),"%s%s",cue->directory,cue->text+cue->bin[i].name);
        if(n<0 || (size_t)n>=sizeof(path) || stat(path,&info) || !S_ISREG(info.st_mode) ||
           (uint64_t)info.st_size!=cue->bin[i].bytes ||
           (recheck && info.st_mtime!=m->modified[i]))return 0;
        m->modified[i]=info.st_mtime;
    }
    return 1;
}

static const char *measureMembers(const Target *target,TargetDiscSet *out) {
    return target->discs->automatic ? automaticSetCheck(target,out) :
        lunaPsxPlaylistRead(target->fullPath,out);
}

const char *lunaPsxDiscSetMeasure(const Target *target,unsigned initial,NpFileDiscSet *out,
    int (*progress)(uint64_t,uint64_t)) {
    if(!out)return "No disc set was selected.";
    memset(out,0,sizeof(*out));
    if(!target || !target->discs || !target->fullPath)return "No disc set was selected.";
    if(target->discs->error[0])return target->discs->error;
    TargetDiscSet current;const char *error=measureMembers(target,&current);
    if(error)return error;
    if(current.count<2 || current.count>LUNA_DISC_LIMIT ||
       current.count!=target->discs->count || strcmp(current.key,target->discs->key) ||
       memcmp(current.paths,target->discs->paths,sizeof(current.paths)))return "The disc set changed. Rescan the library.";
    if(initial>=current.count)return "The starting disc is unavailable. Choose a starting disc again.";
    struct stat before[LUNA_DISC_LIMIT];uint64_t total=0,done=0;
    CueMeasurement *sheets[LUNA_DISC_LIMIT]={0};
    char path[264];
    unsigned char *buffer=malloc(65536),hashes[LUNA_DISC_LIMIT][32];
    if(!buffer)return "Not enough memory to validate the disc set.";
    NpFileDiscSet result={0};result.magic=NP_DISC_SET_MAGIC;result.version=1;
    result.size=sizeof(result);result.count=current.count;result.initial=initial;
    for(unsigned i=0;i<current.count;++i) {
        if(!memberPath(target,i,path) || stat(path,&before[i]) || !S_ISREG(before[i].st_mode) ||
           before[i].st_size<=0 || (uint64_t)before[i].st_size>INT32_MAX) {
            error="A disc is missing, unreadable or too large.";break;
        }
        NpFileDiscEntry *entry=&result.entries[i];
        memcpy(entry->path,current.paths[i],sizeof(entry->path));
        entry->image_bytes=before[i].st_size;
        if(np_cue_filename(path)) {
            CueMeasurement *m=sheets[i]=malloc(sizeof(*m));
            if(!m){error="Not enough memory to validate the disc set.";break;}
            error=lunaPsxCueOpen(&m->cue,path,&m->ioError);
            if(error || !checkBacking(m,0)){error="Cannot validate a CUE sheet or its BIN files.";break;}
            entry->image_bytes=m->cue.image_bytes;
        }
        total+=entry->image_bytes;
    }
    for(unsigned i=0;i<current.count && !error;++i) {
        NpFileDiscEntry *entry=&result.entries[i];memberPath(target,i,path);
        NpCue *cue=sheets[i]?&sheets[i]->cue:NULL;
        FILE *file=cue?NULL:fopen(path,"rb");
        if(!cue && !file){error="Cannot open a disc in the set.";break;}
        NpSha256 sha;np_sha256_init(&sha);
        for(uint32_t offset=0;offset<entry->image_bytes;) {
            if(progress && progress(done,total)){error="Disc validation cancelled.";break;}
            unsigned take=(unsigned)(entry->image_bytes-offset);
            if(take>65536)take=65536;
            if(cue ? np_cue_read(cue,offset,buffer,take)!=(int)take : fread(buffer,1,take,file)!=take) {
                error="Cannot read a complete disc image.";break;
            }
            // Use the same first chunk for the descriptor and the complete hash.
            if(!offset) {
                const unsigned n=NP_FILE_HEADER_HASH_BYTES;
                NpVcdInfo info;
                if(take<n){error="Cannot read a disc header.";break;}
                error=np_vcd_check(buffer,n,entry->image_bytes,&info);
                if(error)break;
                entry->sectors=info.sectors;entry->tracks=info.tracks;
                np_boot_sha256(buffer,n,entry->header_sha256);
                if(cue) {
                    np_boot_sha256(cue->identity,sizeof(cue->identity),entry->toc_sha256);
                    error=np_file_disc_cue_check(entry,buffer,n,cue->identity);
                } else {
                    np_boot_sha256(buffer,1024,entry->toc_sha256);
                    error=np_file_disc_entry_check(entry,buffer,n);
                }
                if(error)break;
            }
            np_sha256_update(&sha,buffer,take);done+=take;offset+=take;
        }
        if(cue) {
            if(np_cue_close(cue)<0 && !error)error="Cannot close a BIN file.";
        } else {
            if(!error && (ferror(file) || fseek(file,0,SEEK_END) || ftell(file)!=before[i].st_size))error="A disc changed during validation.";
            if(fclose(file) && !error)error="Cannot close a disc image.";
        }
        if(!error) {
            np_sha256_final(&sha,hashes[i]);
            for(unsigned j=0;j<i;++j)if(!memcmp(hashes[j],hashes[i],32))error="Two entries contain the same disc image. Correct the disc set.";
        }
    }
    if(!error && progress && progress(total,total))error="Disc validation cancelled.";
    // A later disc can take minutes to read. Reparse the sheet and check all
    // source sizes and modification times after the last progress callback.
    for(unsigned i=0;!error && i<current.count;++i) {
        struct stat after;memberPath(target,i,path);
        if(stat(path,&after) || !sameFile(&before[i],&after)){error="A disc changed during validation.";break;}
        CueMeasurement *m=sheets[i];
        if(m) {
            unsigned char identity[20];
            memcpy(identity,m->cue.identity,sizeof(identity));
            if(lunaPsxCueOpen(&m->cue,path,&m->ioError) ||
               memcmp(identity,m->cue.identity,sizeof(identity)) || !checkBacking(m,1))
                error="A CUE sheet or BIN file changed during validation.";
        }
    }
    TargetDiscSet after;
    if(!error && (measureMembers(target,&after) || after.count!=current.count ||
        strcmp(after.key,current.key) || memcmp(after.paths,current.paths,sizeof(current.paths))))error="The disc set changed during validation.";
    for(unsigned i=0;i<current.count;++i)if(sheets[i]) {
        np_cue_close(&sheets[i]->cue);
        free(sheets[i]);
    }
    free(buffer);
    for(unsigned i=0;!error && i<current.count;++i) {
        char root[8];snprintf(root,sizeof(root),"%.*s",(int)lunaPsxRootLength(target->fullPath),target->fullPath);
        error=lunaPsxDiscIdentityCheck(root,current.key,current.paths[i],result.entries[i].image_bytes,hashes[i]);
    }
    if(!error)*out=result;
    return error;
}
