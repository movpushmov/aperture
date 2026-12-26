// Small read-only interface to libgit2. HTTPS fetches go into a fresh bare
// repository in the caller's temporary directory. No checkout, prompts,
// filters, hooks, credential helpers, submodules or working-tree reads.
#include <git2.h>
#include <stdio.h>
#include <string.h>
#include <limits.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#include <ctype.h>
#endif

static int fail(const char *what) {
    const git_error *e = git_error_last();
    fprintf(stderr,"%s%s%s\n",what,e?" · ":"",e?e->message:"");
    return 1;
}

static int progress(const git_indexer_progress *p, void *payload) {
    (void)payload;
    return p->received_bytes > 128UL*1024*1024 || p->total_objects > 100000 ? -1 : 0;
}

static int fetch(const char *url, const char *want) {
    git_repository *repo = NULL;
    git_remote *remote = NULL;
    git_fetch_options options;
    git_repository_init_options init;
    int result = 1;
    if (strncmp(url,"https://",8) || strchr(url,'@') || strchr(url,'\\')) return 2;
    if (want[0] && (strlen(want)!=40 || strspn(want,"0123456789abcdef")!=40)) return 2;
#ifdef __APPLE__
    if (git_libgit2_opts(GIT_OPT_SET_SSL_CERT_LOCATIONS,"/etc/ssl/cert.pem",NULL)<0) return fail("TLS");
#endif
    if (git_repository_init_options_init(&init,GIT_REPOSITORY_INIT_OPTIONS_VERSION)<0) return fail("init");
    init.flags=GIT_REPOSITORY_INIT_BARE|GIT_REPOSITORY_INIT_NO_REINIT|GIT_REPOSITORY_INIT_MKDIR;
    if (git_repository_init_ext(&repo,"repo",&init)<0) return fail("init");
    if (git_remote_create_anonymous(&remote,repo,url)<0 ||
        git_fetch_options_init(&options,GIT_FETCH_OPTIONS_VERSION)<0) goto done;
    options.callbacks.transfer_progress=progress;
    options.follow_redirects=GIT_REMOTE_REDIRECT_NONE;
    options.download_tags=GIT_REMOTE_DOWNLOAD_TAGS_NONE;
    options.depth=1;
    char spec[96];
    snprintf(spec,sizeof spec,"%s:refs/aperture/source",want[0]?want:"HEAD");
    char *specs[]={spec};
    git_strarray refspecs={specs,1};
    if (git_remote_fetch(remote,&refspecs,&options,NULL)<0) goto done;
    result=0;
done:
    if (result) fail("fetch");
    git_remote_free(remote);
    git_repository_free(repo);
    return result;
}

static int read_object(int argc,char **argv) {
    git_repository *repo=NULL;
    git_object *object=NULL;
    git_tree *tree=NULL;
    git_tree_entry *entry=NULL;
    git_blob *blob=NULL;
    git_odb *odb=NULL;
    int result=1;
#ifdef _WIN32
    if (argc<4 || !isalpha((unsigned char)argv[2][0]) || argv[2][1]!=':' ||
        (argv[2][2]!='\\' && argv[2][2]!='/')) return 2;
    for (char *p=argv[2]; *p; ++p) if (*p=='\\') *p='/';
#else
    if (argc<4 || *argv[2]!='/') return 2;
#endif
    const char *ref=argv[3];
    if (strcmp(ref,"HEAD") && strcmp(ref,"refs/aperture/source") &&
        (strlen(ref)!=40 || strspn(ref,"0123456789abcdef")!=40)) return 2;
    if (git_repository_open_ext(&repo,argv[2],GIT_REPOSITORY_OPEN_NO_SEARCH,NULL)<0 ||
        git_revparse_single(&object,repo,ref)<0 ||
        git_object_type(object)!=GIT_OBJECT_COMMIT) goto done;
    if (!strcmp(argv[1],"commit")) {
        puts(git_oid_tostr_s(git_object_id(object)));
        result=0; goto done;
    }
    if (git_commit_tree(&tree,(git_commit *)object)<0) goto done;
    if (!strcmp(argv[1],"list")) {
        for (size_t i=0;i<git_tree_entrycount(tree);++i) {
            const git_tree_entry *e=git_tree_entry_byindex(tree,i);
            if (git_tree_entry_type(e)!=GIT_OBJECT_BLOB || git_tree_entry_filemode(e)==GIT_FILEMODE_LINK) continue;
            const char *name=git_tree_entry_name(e);
            size_t length=strlen(name)+1;
            if (fwrite(name,1,length,stdout)!=length) goto done;
        }
    } else if (argc==5 && !strcmp(argv[1],"blob")) {
        size_t bytes;
        git_object_t type;
        if (git_tree_entry_bypath(&entry,tree,argv[4])<0 ||
            git_tree_entry_filemode(entry)==GIT_FILEMODE_LINK ||
            git_tree_entry_type(entry)!=GIT_OBJECT_BLOB ||
            git_repository_odb(&odb,repo)<0 ||
            git_odb_read_header(&bytes,&type,odb,git_tree_entry_id(entry))<0 ||
            type!=GIT_OBJECT_BLOB || bytes>32UL*1024*1024 ||
            git_blob_lookup(&blob,repo,git_tree_entry_id(entry))<0) goto done;
        const git_object_size_t n=git_blob_rawsize(blob);
        if (n>32UL*1024*1024 || fwrite(git_blob_rawcontent(blob),1,n,stdout)!=n) goto done;
    } else goto done;
    result=0;
done:
    if (result) fail("read Git object");
    git_odb_free(odb); git_blob_free(blob); git_tree_entry_free(entry); git_tree_free(tree);
    git_object_free(object); git_repository_free(repo);
    return result;
}

static int run(int argc,char **argv) {
    if (argc<4 || git_libgit2_init()<0) return 2;
    git_libgit2_opts(GIT_OPT_SET_SEARCH_PATH,GIT_CONFIG_LEVEL_SYSTEM,"");
    git_libgit2_opts(GIT_OPT_SET_SEARCH_PATH,GIT_CONFIG_LEVEL_GLOBAL,"");
    git_libgit2_opts(GIT_OPT_SET_SEARCH_PATH,GIT_CONFIG_LEVEL_XDG,"");
    int status=!strcmp(argv[1],"fetch")?fetch(argv[2],argv[3]):read_object(argc,argv);
    git_libgit2_shutdown();
    return status;
}

#ifdef _WIN32
// Keep arbitrary blobs intact and pass Unicode paths to libgit2 as UTF-8.
int wmain(int argc, wchar_t **wide) {
    if (argc<4 || argc>5 || _setmode(_fileno(stdout),_O_BINARY)<0) return 2;
    char *argv[6] = {0};
    int result=2;
    for (int i=0;i<argc;++i) {
        int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,wide[i],-1,NULL,0,NULL,NULL);
        if (!n || !(argv[i]=malloc(n)) || !WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,wide[i],-1,argv[i],n,NULL,NULL)) goto done;
    }
    result=run(argc,argv);
done:
    for (int i=0;i<argc;++i) free(argv[i]);
    return result;
}
#else
int main(int argc,char **argv) { return run(argc,argv); }
#endif
