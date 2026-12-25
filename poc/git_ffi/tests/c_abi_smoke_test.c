#include "codereader_git_ffi.h"

#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    uint32_t abi = cr_git_ffi_abi_version();
    if (abi != CR_GIT_FFI_ABI_VERSION) {
        fprintf(stderr, "ABI version mismatch: got %u, expected %u\n",
                abi, CR_GIT_FFI_ABI_VERSION);
        return 1;
    }

    /* Verify NULL free safety. */
    cr_git_free_string(NULL);

    const char *target_path = (argc > 1 && argv[1] != NULL) ? argv[1] : ".";
    char *json = cr_git_inspect_repo(target_path);
    if (json == NULL) {
        fprintf(stderr, "cr_git_inspect_repo returned NULL\n");
        return 2;
    }

    printf("%s\n", json);

    int ok = (strstr(json, "\"ok\":true") != NULL) ? 0 : 3;
    cr_git_free_string(json);
    return ok;
}
