#include <stdio.h>
#include <sqlite3.h>

#include "edgelink_version.h"

int main(void) {
    printf("EdgeLink Linux Gateway v%s\n", EDGELINK_VERSION_STR);
    printf("SQLite runtime version: %s\n", sqlite3_libversion());
    printf("Skeleton build OK.\n");
    return 0;
}
