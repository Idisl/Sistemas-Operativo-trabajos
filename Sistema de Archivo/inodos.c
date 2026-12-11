
#include "vfs.h"
#include <string.h>

int inodo_leer(VFS *v, uint32_t n, Inodo *in)
{
    if (n >= v->sb.total_inodos) {
        fprintf(stderr, "Error: nodo-i %u fuera de rango\n", n);
        return -1;
    }
    off_t off = (off_t)v->sb.ini_tabla_inodos * VFS_BLOQUE + (off_t)n * sizeof(Inodo);
    if (fseeko(v->f, off, SEEK_SET) != 0 || fread(in, sizeof *in, 1, v->f) != 1) {
        fprintf(stderr, "Error: no se pudo leer el nodo-i %u\n", n);
        return -1;
    }
    return 0;
}

int inodo_escribir(VFS *v, uint32_t n, const Inodo *in)
{
    if (n >= v->sb.total_inodos) {
        fprintf(stderr, "Error: nodo-i %u fuera de rango\n", n);
        return -1;
    }
    off_t off = (off_t)v->sb.ini_tabla_inodos * VFS_BLOQUE + (off_t)n * sizeof(Inodo);
    if (fseeko(v->f, off, SEEK_SET) != 0 || fwrite(in, sizeof *in, 1, v->f) != 1) {
        fprintf(stderr, "Error: no se pudo escribir el nodo-i %u\n", n);
        return -1;
    }
    return 0;
}

uint32_t indices_para(uint32_t nb)
{
    uint32_t n = 0;

    if (nb > VFS_NUM_DIRECTOS)
        n += 1;                                            
    if (nb > VFS_NUM_DIRECTOS + VFS_PTRS_BLOQUE) {
        uint32_t resto = nb - VFS_NUM_DIRECTOS - VFS_PTRS_BLOQUE;
        n += 1 + (resto + VFS_PTRS_BLOQUE - 1) / VFS_PTRS_BLOQUE; 
    }
    return n;
}

static int liberar_uno(VFS *v, uint32_t blq, uint32_t *cnt)
{
    int r = bmp_dato_liberar(v, blq);
    if (r < 0)
        return -1;
    *cnt += (uint32_t)r;
    return 0;
}

static int liberar_indice(VFS *v, uint32_t blq, int nivel, uint32_t *cnt)
{
    uint32_t tabla[VFS_PTRS_BLOQUE];
    int rc = 0;

    if (!ptr_datos_valido(v, blq)) {
        fprintf(stderr, "Aviso: bloque de indices invalido (%u)\n", blq);
        return -1;
    }
    if (blq_leer(v, blq, tabla))
        return -1;

    for (uint32_t j = 0; j < VFS_PTRS_BLOQUE; j++) {
        if (tabla[j] == 0)
            continue;
        if (nivel == 1) {
            if (liberar_uno(v, tabla[j], cnt))
                rc = -1;
        } else {
            if (liberar_indice(v, tabla[j], 1, cnt))
                rc = -1;
        }
    }
    if (liberar_uno(v, blq, cnt))
        rc = -1;
    return rc;
}

int inodo_liberar_bloques(VFS *v, const Inodo *in, uint32_t *liberados)
{
    uint32_t cnt = 0;
    int rc = 0;

    for (uint32_t i = 0; i < VFS_NUM_DIRECTOS; i++)
        if (in->directos[i] && liberar_uno(v, in->directos[i], &cnt))
            rc = -1;

    if (in->indirecto_simple && liberar_indice(v, in->indirecto_simple, 1, &cnt))
        rc = -1;

    if (in->indirecto_doble && liberar_indice(v, in->indirecto_doble, 2, &cnt))
        rc = -1;

    if (liberados)
        *liberados = cnt;
    return rc;
}

void cache_init(CacheIdx *c)
{
    memset(c, 0, sizeof *c);
    c->l2_pos = -1;
}

static int cargar_indice(VFS *v, uint32_t blq, uint32_t *tabla)
{
    if (!ptr_datos_valido(v, blq)) {
        fprintf(stderr, "Error: bloque de indices invalido (%u); archivo corrupto\n", blq);
        return -1;
    }
    return blq_leer(v, blq, tabla);
}

int inodo_bloque_logico(VFS *v, const Inodo *in, uint32_t i, CacheIdx *c, uint32_t *blq)
{
    uint32_t r;

    if (i < VFS_NUM_DIRECTOS) {
        r = in->directos[i];
    } else if (i < VFS_NUM_DIRECTOS + VFS_PTRS_BLOQUE) {
        if (!c->simple_ok) {
            if (cargar_indice(v, in->indirecto_simple, c->simple))
                return -1;
            c->simple_ok = 1;
        }
        r = c->simple[i - VFS_NUM_DIRECTOS];
    } else {
        uint32_t j = i - VFS_NUM_DIRECTOS - VFS_PTRS_BLOQUE;
        uint32_t a = j / VFS_PTRS_BLOQUE;
        uint32_t b = j % VFS_PTRS_BLOQUE;

        if (!c->l1_ok) {
            if (cargar_indice(v, in->indirecto_doble, c->l1))
                return -1;
            c->l1_ok = 1;
        }
        if (c->l2_pos != (int64_t)a) {
            if (cargar_indice(v, c->l1[a], c->l2))
                return -1;
            c->l2_pos = (int64_t)a;
        }
        r = c->l2[b];
    }

    if (!ptr_datos_valido(v, r)) {
        fprintf(stderr, "Error: apuntador invalido en el bloque logico %u; archivo corrupto\n", i);
        return -1;
    }
    *blq = r;
    return 0;
}

static off_t dir_offset(const VFS *v, uint32_t pos)
{
    return (off_t)v->sb.ini_directorio * VFS_BLOQUE + (off_t)pos * VFS_ENTRADA_TAM;
}

int dir_leer(VFS *v, uint32_t pos, Entrada *e)
{
    if (pos >= v->sb.num_entradas)
        return -1;
    if (fseeko(v->f, dir_offset(v, pos), SEEK_SET) != 0 ||
        fread(e, sizeof *e, 1, v->f) != 1) {
        fprintf(stderr, "Error: no se pudo leer la entrada %u del directorio\n", pos);
        return -1;
    }
    e->nombre[VFS_NOMBRE_MAX] = '\0';   
    return 0;
}

int dir_escribir(VFS *v, uint32_t pos, const Entrada *e)
{
    if (pos >= v->sb.num_entradas)
        return -1;
    if (fseeko(v->f, dir_offset(v, pos), SEEK_SET) != 0 ||
        fwrite(e, sizeof *e, 1, v->f) != 1) {
        fprintf(stderr, "Error: no se pudo escribir la entrada %u del directorio\n", pos);
        return -1;
    }
    return 0;
}

int dir_buscar(VFS *v, const char *nombre, uint32_t *pos, uint32_t *ino)
{
    Entrada e;

    for (uint32_t i = 0; i < v->sb.num_entradas; i++) {
        if (dir_leer(v, i, &e))
            return -1;
        if (e.nombre[0] != '\0' && strcmp(e.nombre, nombre) == 0) {
            if (pos) *pos = i;
            if (ino) *ino = e.inodo;
            return 1;
        }
    }
    return 0;
}

int dir_buscar_libre(VFS *v, uint32_t *pos)
{
    Entrada e;

    for (uint32_t i = 0; i < v->sb.num_entradas; i++) {
        if (dir_leer(v, i, &e))
            return -1;
        if (e.nombre[0] == '\0') {
            *pos = i;
            return 1;
        }
    }
    return 0;
}
