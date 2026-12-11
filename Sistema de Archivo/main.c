
#include "vfs.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

static void uso(const char *prog)
{
    fprintf(stderr,
            "Uso:\n"
            "  %s formatear [-f] <archivo_disco> <tamano_MB>\n"
            "  %s copiar [rv|vr] <archivo_disco> <archivo_origen> <archivo_destino>\n"
            "  %s borrar <archivo_disco> <nombre_archivo_virtual>\n"
            "  %s listar <archivo_disco>\n"
            "\n"
            "  rv: Real -> Virtual (origen = archivo real, destino = nombre virtual)\n"
            "  vr: Virtual -> Real (origen = nombre virtual, destino = archivo real)\n"
            "  -f: formatear sin pedir confirmacion si el archivo ya existe\n",
            prog, prog, prog, prog);
}

int main(int argc, char **argv)
{
    const char *prog = argv[0];

    if (argc < 2) {
        uso(prog);
        return 1;
    }

    if (strcmp(argv[1], "formatear") == 0) {
        int forzar = 0;
        int a = 2;

        if (a < argc && strcmp(argv[a], "-f") == 0) {
            forzar = 1;
            a++;
        }
        if (argc - a != 2) {
            uso(prog);
            return 1;
        }

        char *fin;
        errno = 0;
        long mb = strtol(argv[a + 1], &fin, 10);
        if (errno != 0 || fin == argv[a + 1] || *fin != '\0' || mb <= 0) {
            fprintf(stderr, "Error: tamano_MB invalido: '%s'\n", argv[a + 1]);
            return 1;
        }
        if ((unsigned long)mb > VFS_MAX_MB) {
            fprintf(stderr, "Error: el tamano maximo permitido es %u MB\n", VFS_MAX_MB);
            return 1;
        }
        return cmd_formatear(argv[a], (uint32_t)mb, forzar) == 0 ? 0 : 1;
    }

    if (strcmp(argv[1], "copiar") == 0) {
        if (argc != 6) {
            uso(prog);
            return 1;
        }
        return cmd_copiar(argv[2], argv[3], argv[4], argv[5]) == 0 ? 0 : 1;
    }

    if (strcmp(argv[1], "borrar") == 0) {
        if (argc != 4) {
            uso(prog);
            return 1;
        }
        return cmd_borrar(argv[2], argv[3]) == 0 ? 0 : 1;
    }

    if (strcmp(argv[1], "listar") == 0) {
        if (argc != 3) {
            uso(prog);
            return 1;
        }
        return cmd_listar(argv[2]) == 0 ? 0 : 1;
    }

    fprintf(stderr, "Error: comando desconocido '%s'\n\n", argv[1]);
    uso(prog);
    return 1;
}
