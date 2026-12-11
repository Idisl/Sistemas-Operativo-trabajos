
#include "vfs.h"
#include <string.h>

int blq_leer(VFS *v, uint32_t n, void *buf)
{
    if (n >= v->sb.total_bloques) {
        fprintf(stderr, "Error: bloque %u fuera de rango (total %u)\n",
                n, v->sb.total_bloques);
        return -1;
    }
    if (fseeko(v->f, (off_t)n * VFS_BLOQUE, SEEK_SET) != 0 ||
        fread(buf, 1, VFS_BLOQUE, v->f) != VFS_BLOQUE) {
        fprintf(stderr, "Error: no se pudo leer el bloque %u\n", n);
        return -1;
    }
    return 0;
}

int blq_escribir(VFS *v, uint32_t n, const void *buf)
{
    if (n >= v->sb.total_bloques) {
        fprintf(stderr, "Error: bloque %u fuera de rango (total %u)\n",
                n, v->sb.total_bloques);
        return -1;
    }
    if (fseeko(v->f, (off_t)n * VFS_BLOQUE, SEEK_SET) != 0 ||
        fwrite(buf, 1, VFS_BLOQUE, v->f) != VFS_BLOQUE) {
        fprintf(stderr, "Error: no se pudo escribir el bloque %u\n", n);
        return -1;
    }
    return 0;
}

int sb_guardar(VFS *v)
{
    uint8_t buf[VFS_BLOQUE];
    memset(buf, 0, sizeof buf);
    memcpy(buf, &v->sb, sizeof v->sb);
    return blq_escribir(v, 0, buf);
}

int ptr_datos_valido(const VFS *v, uint32_t blq)
{
    return blq >= v->sb.ini_datos && blq < v->sb.total_bloques;
}

int vfs_abrir(VFS *v, const char *ruta)
{
    uint8_t buf[VFS_BLOQUE];
    char magia[16];

    memset(v, 0, sizeof *v);
    v->f = fopen(ruta, "r+b");
    if (!v->f) {
        perror(ruta);
        return -1;
    }
    if (fread(buf, 1, VFS_BLOQUE, v->f) != VFS_BLOQUE) {
        fprintf(stderr, "Error: '%s' no es un disco VFS valido (archivo muy pequeno)\n", ruta);
        goto fallo;
    }
    memcpy(&v->sb, buf, sizeof v->sb);

    const Superbloque *s = &v->sb;
    memcpy(magia, VFS_MAGIA, sizeof magia);
    if (memcmp(s->magia, magia, sizeof magia) != 0) {
        fprintf(stderr, "Error: '%s' no tiene la firma %s (no es un disco VFS)\n", ruta, VFS_MAGIA);
        goto fallo;
    }
    
    if (s->tam_bloque != VFS_BLOQUE || s->total_inodos != VFS_NUM_INODOS ||
        s->ini_bmp_inodos != 1 || s->ini_bmp_datos != 2 ||
        s->ini_tabla_inodos != s->ini_bmp_datos + s->blq_bmp_datos ||
        s->ini_directorio != s->ini_tabla_inodos + s->blq_tabla_inodos ||
        s->ini_datos != s->ini_directorio + s->blq_directorio ||
        s->ini_datos >= s->total_bloques ||
        s->total_datos != s->total_bloques - s->ini_datos ||
        s->blq_bmp_datos * VFS_BITS_BLOQUE < s->total_datos ||
        s->num_entradas > s->blq_directorio * VFS_ENTRADAS_BLOQUE ||
        s->inodos_libres > s->total_inodos ||
        s->bloques_libres > s->total_datos) {
        fprintf(stderr, "Error: superbloque corrupto o incoherente en '%s'\n", ruta);
        goto fallo;
    }

    if (fseeko(v->f, 0, SEEK_END) != 0 ||
        (uint64_t)ftello(v->f) < (uint64_t)s->total_bloques * VFS_BLOQUE) {
        fprintf(stderr, "Error: '%s' esta truncado (menor al tamano declarado)\n", ruta);
        goto fallo;
    }
    return 0;

fallo:
    fclose(v->f);
    v->f = NULL;
    return -1;
}

void vfs_cerrar(VFS *v)
{
    if (v->f) {
        if (fclose(v->f) != 0)
            perror("fclose");
        v->f = NULL;
    }
}

int bmp_inodo_asignar(VFS *v, uint32_t *ino)
{
    uint8_t buf[VFS_BLOQUE];

    if (blq_leer(v, v->sb.ini_bmp_inodos, buf))
        return -1;
    for (uint32_t i = 0; i < v->sb.total_inodos; i++) {
        if (!bit_get(buf, i)) {
            bit_set(buf, i);
            if (blq_escribir(v, v->sb.ini_bmp_inodos, buf))
                return -1;
            v->sb.inodos_libres--;
            *ino = i;
            return 0;
        }
    }
    fprintf(stderr, "Error: no hay nodos-i libres\n");
    return -1;
}

int bmp_inodo_liberar(VFS *v, uint32_t ino)
{
    uint8_t buf[VFS_BLOQUE];

    if (ino >= v->sb.total_inodos) {
        fprintf(stderr, "Error: nodo-i %u fuera de rango\n", ino);
        return -1;
    }
    if (blq_leer(v, v->sb.ini_bmp_inodos, buf))
        return -1;
    if (!bit_get(buf, ino)) {
        fprintf(stderr, "Aviso: el nodo-i %u ya estaba libre en el bitmap\n", ino);
        return 0;
    }
    bit_clear(buf, ino);
    if (blq_escribir(v, v->sb.ini_bmp_inodos, buf))
        return -1;
    v->sb.inodos_libres++;
    return 0;
}

int bmp_dato_asignar(VFS *v, uint32_t *blq)
{
    uint8_t buf[VFS_BLOQUE];
    uint32_t nb = v->sb.blq_bmp_datos;

    for (uint32_t k = 0; k < nb; k++) {
        uint32_t b = (v->hint_bmp + k) % nb;

        if (blq_leer(v, v->sb.ini_bmp_datos + b, buf))
            return -1;
        for (uint32_t j = 0; j < VFS_BLOQUE; j++) {
            if (buf[j] == 0xFF)
                continue;
            for (uint32_t bit = 0; bit < 8; bit++) {
                uint32_t idx = b * VFS_BITS_BLOQUE + j * 8 + bit;

                if (idx >= v->sb.total_datos)
                    goto siguiente;        
                if (!bit_get(buf, j * 8 + bit)) {
                    bit_set(buf, j * 8 + bit);
                    if (blq_escribir(v, v->sb.ini_bmp_datos + b, buf))
                        return -1;
                    v->sb.bloques_libres--;
                    v->hint_bmp = b;
                    *blq = v->sb.ini_datos + idx;
                    return 0;
                }
            }
        }
siguiente:;
    }
    fprintf(stderr, "Error: no hay bloques de datos libres\n");
    return -1;
}

int bmp_dato_liberar(VFS *v, uint32_t blq)
{
    uint8_t buf[VFS_BLOQUE];

    if (!ptr_datos_valido(v, blq)) {
        fprintf(stderr, "Aviso: apuntador de bloque invalido (%u); posible corrupcion\n", blq);
        return -1;
    }
    uint32_t idx = blq - v->sb.ini_datos;
    uint32_t b   = idx / VFS_BITS_BLOQUE;
    uint32_t bit = idx % VFS_BITS_BLOQUE;

    if (blq_leer(v, v->sb.ini_bmp_datos + b, buf))
        return -1;
    if (!bit_get(buf, bit)) {
        fprintf(stderr, "Aviso: el bloque %u ya estaba libre en el bitmap\n", blq);
        return 0;
    }
    bit_clear(buf, bit);
    if (blq_escribir(v, v->sb.ini_bmp_datos + b, buf))
        return -1;
    v->sb.bloques_libres++;
    if (b < v->hint_bmp)
        v->hint_bmp = b;
    return 1;
}
int bmp_contar_libres_inodos(VFS *v, uint32_t *n)
{
    uint8_t buf[VFS_BLOQUE];
    uint32_t libres = 0;

    if (blq_leer(v, v->sb.ini_bmp_inodos, buf))
        return -1;
    for (uint32_t i = 0; i < v->sb.total_inodos; i++)
        if (!bit_get(buf, i))
            libres++;
    *n = libres;
    return 0;
}

int bmp_contar_libres_datos(VFS *v, uint32_t *n)
{
    uint8_t buf[VFS_BLOQUE];
    uint32_t libres = 0;

    for (uint32_t b = 0; b < v->sb.blq_bmp_datos; b++) {
        if (blq_leer(v, v->sb.ini_bmp_datos + b, buf))
            return -1;
        for (uint32_t i = 0; i < VFS_BITS_BLOQUE; i++) {
            uint32_t idx = b * VFS_BITS_BLOQUE + i;
            if (idx >= v->sb.total_datos)
                break;
            if (!bit_get(buf, i))
                libres++;
        }
    }
    *n = libres;
    return 0;
}
