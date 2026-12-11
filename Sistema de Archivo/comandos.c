
#include "vfs.h"
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

static int nombre_valido(const char *n)
{
    size_t l = strlen(n);

    if (l == 0 || l > VFS_NOMBRE_MAX) {
        fprintf(stderr, "Error: el nombre virtual debe tener entre 1 y %u caracteres\n",
                VFS_NOMBRE_MAX);
        return 0;
    }
    if (strchr(n, '/')) {
        fprintf(stderr, "Error: el sistema es plano; el nombre virtual no puede contener '/'\n");
        return 0;
    }
    return 1;
}

int cmd_formatear(const char *disco, uint32_t mb, int forzar)
{
    if (mb == 0 || mb > VFS_MAX_MB) {
        fprintf(stderr, "Error: el tamano debe estar entre 1 y %u MB\n", VFS_MAX_MB);
        return -1;
    }

    Superbloque s;
    memset(&s, 0, sizeof s);
    memcpy(s.magia, VFS_MAGIA, sizeof s.magia);

    uint32_t N  = mb * (1024u * 1024u / VFS_BLOQUE);
    uint32_t kb = (N + VFS_BITS_BLOQUE - 1) / VFS_BITS_BLOQUE;

    s.tam_bloque       = VFS_BLOQUE;
    s.total_bloques    = N;
    s.total_inodos     = VFS_NUM_INODOS;
    s.ini_bmp_inodos   = 1;
    s.ini_bmp_datos    = 2;
    s.blq_bmp_datos    = kb;
    s.ini_tabla_inodos = s.ini_bmp_datos + kb;
    s.blq_tabla_inodos = (VFS_NUM_INODOS * (uint32_t)sizeof(Inodo) + VFS_BLOQUE - 1) / VFS_BLOQUE;
    s.ini_directorio   = s.ini_tabla_inodos + s.blq_tabla_inodos;
    s.num_entradas     = VFS_NUM_INODOS;
    s.blq_directorio   = (s.num_entradas * VFS_ENTRADA_TAM + VFS_BLOQUE - 1) / VFS_BLOQUE;
    s.ini_datos        = s.ini_directorio + s.blq_directorio;

    if (N < s.ini_datos + VFS_MIN_BLOQUES_DATOS) {
        fprintf(stderr, "Error: %u MB no alcanzan para las regiones de control (%u bloques) "
                        "y un area de datos minima (%u bloques)\n",
                mb, s.ini_datos, VFS_MIN_BLOQUES_DATOS);
        return -1;
    }
    s.total_datos    = N - s.ini_datos;
    s.inodos_libres  = s.total_inodos;
    s.bloques_libres = s.total_datos;

    if (access(disco, F_OK) == 0 && !forzar) {
        char resp[16];

        printf("El archivo '%s' ya existe. ¿Sobrescribirlo? (s/N): ", disco);
        fflush(stdout);
        if (!fgets(resp, sizeof resp, stdin) ||
            (resp[0] != 's' && resp[0] != 'S' && resp[0] != 'y' && resp[0] != 'Y')) {
            printf("Operacion cancelada.\n");
            return -1;
        }
    }

    VFS v;
    memset(&v, 0, sizeof v);
    v.f = fopen(disco, "w+b");
    if (!v.f) {
        perror(disco);
        return -1;
    }

    static uint8_t ceros[64 * 1024];           
    uint64_t restante = (uint64_t)N * VFS_BLOQUE;
    while (restante > 0) {
        size_t n = restante < sizeof ceros ? (size_t)restante : sizeof ceros;
        if (fwrite(ceros, 1, n, v.f) != n) {
            perror("Error al inicializar el disco");
            fclose(v.f);
            unlink(disco);
            return -1;
        }
        restante -= n;
    }

    v.sb = s;
    if (sb_guardar(&v)) {
        fclose(v.f);
        unlink(disco);
        return -1;
    }
    if (fclose(v.f) != 0) {
        perror("fclose");
        return -1;
    }

    printf("Disco '%s' formateado: %u MB (%u bloques de %u bytes)\n", disco, mb, N, VFS_BLOQUE);
    printf("  Superbloque        : bloque 0\n");
    printf("  Bitmap de nodos-i  : bloque %u\n", s.ini_bmp_inodos);
    printf("  Bitmap de datos    : bloques %u-%u\n", s.ini_bmp_datos, s.ini_bmp_datos + kb - 1);
    printf("  Tabla de nodos-i   : bloques %u-%u (%u nodos-i de %zu bytes)\n",
           s.ini_tabla_inodos, s.ini_directorio - 1, s.total_inodos, sizeof(Inodo));
    printf("  Directorio raiz    : bloques %u-%u (%u entradas)\n",
           s.ini_directorio, s.ini_datos - 1, s.num_entradas);
    printf("  Area de datos      : bloques %u-%u (%u bloques)\n",
           s.ini_datos, N - 1, s.total_datos);
    return 0;
}

typedef struct {
    VFS     *v;
    Inodo    in;
    uint32_t simple[VFS_PTRS_BLOQUE];
    uint32_t l1[VFS_PTRS_BLOQUE];
    uint32_t l2[VFS_PTRS_BLOQUE];
    int      l2_activo;
    uint32_t l2_pos;
} Constructor;

static int cons_preparar(Constructor *c, uint32_t i)
{
    VFS *v = c->v;
    uint32_t blq;

    if (i < VFS_NUM_DIRECTOS)
        return 0;
    i -= VFS_NUM_DIRECTOS;

    if (i < VFS_PTRS_BLOQUE) {                   
        if (i == 0) {
            if (bmp_dato_asignar(v, &blq))
                return -1;
            c->in.indirecto_simple = blq;
            memset(c->simple, 0, sizeof c->simple);
        }
        return 0;
    }
    i -= VFS_PTRS_BLOQUE;                          

    if (i == 0) {
        if (bmp_dato_asignar(v, &blq))
            return -1;
        c->in.indirecto_doble = blq;
        memset(c->l1, 0, sizeof c->l1);
    }
    if (i % VFS_PTRS_BLOQUE == 0) {                  
        if (c->l2_activo) {
            if (blq_escribir(v, c->l1[c->l2_pos], c->l2))
                return -1;
            c->l2_activo = 0;
        }
        if (bmp_dato_asignar(v, &blq))
            return -1;
        c->l2_pos = i / VFS_PTRS_BLOQUE;
        c->l1[c->l2_pos] = blq;
        memset(c->l2, 0, sizeof c->l2);
        c->l2_activo = 1;
    }
    return 0;
}

static void cons_poner(Constructor *c, uint32_t i, uint32_t blq)
{
    if (i < VFS_NUM_DIRECTOS) {
        c->in.directos[i] = blq;
    } else if (i < VFS_NUM_DIRECTOS + VFS_PTRS_BLOQUE) {
        c->simple[i - VFS_NUM_DIRECTOS] = blq;
    } else {
        uint32_t j = i - VFS_NUM_DIRECTOS - VFS_PTRS_BLOQUE;
        c->l2[j % VFS_PTRS_BLOQUE] = blq;
    }
}

static int cons_flush(Constructor *c)
{
    VFS *v = c->v;
    int rc = 0;

    if (c->l2_activo) {
        if (blq_escribir(v, c->l1[c->l2_pos], c->l2))
            rc = -1;
        c->l2_activo = 0;
    }
    if (c->in.indirecto_simple && blq_escribir(v, c->in.indirecto_simple, c->simple))
        rc = -1;
    if (c->in.indirecto_doble && blq_escribir(v, c->in.indirecto_doble, c->l1))
        rc = -1;
    return rc;
}

static int copiar_rv(VFS *v, const char *origen, const char *nombre)
{
    if (!nombre_valido(nombre))
        return -1;

    int r = dir_buscar(v, nombre, NULL, NULL);
    if (r < 0)
        return -1;
    if (r == 1) {
        fprintf(stderr, "Error: ya existe un archivo virtual llamado '%s'\n", nombre);
        return -1;
    }

    FILE *src = fopen(origen, "rb");
    if (!src) {
        perror(origen);
        return -1;
    }
    struct stat st;
    if (fstat(fileno(src), &st) != 0) {
        perror(origen);
        fclose(src);
        return -1;
    }
    if (!S_ISREG(st.st_mode)) {
        fprintf(stderr, "Error: '%s' no es un archivo regular\n", origen);
        fclose(src);
        return -1;
    }
    if ((uint64_t)st.st_size > VFS_MAX_BYTES_ARCHIVO) {
        fprintf(stderr, "Error: '%s' (%llu bytes) excede la capacidad maxima de un nodo-i "
                        "(%llu bytes, %u bloques)\n",
                origen, (unsigned long long)st.st_size,
                (unsigned long long)VFS_MAX_BYTES_ARCHIVO, VFS_MAX_BLOQUES_ARCHIVO);
        fclose(src);
        return -1;
    }

    uint32_t tam = (uint32_t)st.st_size;
    uint32_t nb  = (tam + VFS_BLOQUE - 1) / VFS_BLOQUE; 
    uint32_t ni  = indices_para(nb);                       
    if (v->sb.inodos_libres == 0) {
        fprintf(stderr, "Error: no hay nodos-i libres\n");
        fclose(src);
        return -1;
    }
    uint32_t pos;
    r = dir_buscar_libre(v, &pos);
    if (r <= 0) {
        if (r == 0)
            fprintf(stderr, "Error: el directorio raiz esta lleno\n");
        fclose(src);
        return -1;
    }
    if (v->sb.bloques_libres < nb + ni) {
        fprintf(stderr, "Error: espacio insuficiente: se requieren %u bloques "
                        "(%u de datos + %u de indices) y solo hay %u libres\n",
                nb + ni, nb, ni, v->sb.bloques_libres);
        fclose(src);
        return -1;
    }

    uint32_t ino;
    if (bmp_inodo_asignar(v, &ino)) {
        fclose(src);
        return -1;
    }

    Constructor c;
    memset(&c, 0, sizeof c);
    c.v = v;
    c.in.ocupado   = 1;
    c.in.tam_bytes = tam;
    c.in.creado    = (int64_t)time(NULL);

    uint8_t buf[VFS_BLOQUE];
    for (uint32_t i = 0; i < nb; i++) {
        size_t esperado = (i == nb - 1) ? (size_t)(tam - (uint64_t)i * VFS_BLOQUE) : VFS_BLOQUE;
        size_t n = fread(buf, 1, esperado, src);
        uint32_t blq;

        if (n != esperado) {
            fprintf(stderr, "Error: lectura incompleta de '%s'\n", origen);
            goto fallo;
        }
        memset(buf + n, 0, VFS_BLOQUE - n);

        if (cons_preparar(&c, i))
            goto fallo;
        if (bmp_dato_asignar(v, &blq))
            goto fallo;
        if (blq_escribir(v, blq, buf)) {
            bmp_dato_liberar(v, blq);
            goto fallo;
        }
        cons_poner(&c, i, blq);
        c.in.bloques++;
    }
    if (fgetc(src) != EOF) {
        fprintf(stderr, "Error: '%s' cambio de tamano durante la copia\n", origen);
        goto fallo;
    }
    fclose(src);
    src = NULL;

    if (cons_flush(&c))
        goto fallo;
    if (inodo_escribir(v, ino, &c.in))
        goto fallo;

    Entrada e;
    memset(&e, 0, sizeof e);
    memcpy(e.nombre, nombre, strlen(nombre));
    e.inodo = ino;
    if (dir_escribir(v, pos, &e))
        goto fallo;
    if (sb_guardar(v))
        goto fallo;

    printf("Copiado '%s' -> '%s' (%u bytes, nodo-i %u, %u bloques de datos + %u de indices)\n",
           origen, nombre, tam, ino, nb, ni);
    return 0;

fallo:
    if (src)
        fclose(src);
    cons_flush(&c);
    inodo_liberar_bloques(v, &c.in, NULL);
    {
        Inodo vacio;
        memset(&vacio, 0, sizeof vacio);
        inodo_escribir(v, ino, &vacio);
    }
    bmp_inodo_liberar(v, ino);
    fprintf(stderr, "La copia no pudo completarse; se revirtieron los cambios.\n");
    return -1;
}

static int copiar_vr(VFS *v, const char *nombre, const char *destino)
{
    uint32_t ino;
    Inodo in;

    int r = dir_buscar(v, nombre, NULL, &ino);
    if (r < 0)
        return -1;
    if (r == 0) {
        fprintf(stderr, "Error: no existe el archivo virtual '%s'\n", nombre);
        return -1;
    }
    if (inodo_leer(v, ino, &in))
        return -1;
    if (!in.ocupado) {
        fprintf(stderr, "Error: el nodo-i %u de '%s' esta marcado como libre (disco corrupto)\n",
                ino, nombre);
        return -1;
    }

    uint32_t nb = (in.tam_bytes + VFS_BLOQUE - 1) / VFS_BLOQUE;
    if (nb != in.bloques || nb > VFS_MAX_BLOQUES_ARCHIVO) {
        fprintf(stderr, "Error: nodo-i %u inconsistente (tamano %u, bloques %u)\n",
                ino, in.tam_bytes, in.bloques);
        return -1;
    }

    FILE *out = fopen(destino, "wb");
    if (!out) {
        perror(destino);
        return -1;
    }

    CacheIdx cache;
    cache_init(&cache);

    uint8_t buf[VFS_BLOQUE];
    uint32_t restante = in.tam_bytes;
    int ok = 1;

    for (uint32_t i = 0; i < nb && ok; i++) {
        uint32_t blq;
        size_t n = restante < VFS_BLOQUE ? restante : VFS_BLOQUE;

        if (inodo_bloque_logico(v, &in, i, &cache, &blq) || blq_leer(v, blq, buf)) {
            ok = 0;
        } else if (fwrite(buf, 1, n, out) != n) {
            perror(destino);
            ok = 0;
        }
        restante -= (uint32_t)n;
    }
    if (fclose(out) != 0) {
        perror(destino);
        ok = 0;
    }
    if (!ok) {
        unlink(destino);
        fprintf(stderr, "La extraccion no pudo completarse.\n");
        return -1;
    }

    printf("Extraido '%s' -> '%s' (%u bytes)\n", nombre, destino, in.tam_bytes);
    return 0;
}

int cmd_copiar(const char *modo, const char *disco, const char *origen, const char *destino)
{
    int rv;

    if (strcmp(modo, "rv") == 0)
        rv = 1;
    else if (strcmp(modo, "vr") == 0)
        rv = 0;
    else {
        fprintf(stderr, "Error: modo '%s' invalido (use rv o vr)\n", modo);
        return -1;
    }

    VFS v;
    if (vfs_abrir(&v, disco))
        return -1;
    int rc = rv ? copiar_rv(&v, origen, destino) : copiar_vr(&v, origen, destino);
    vfs_cerrar(&v);
    return rc;
}
int cmd_borrar(const char *disco, const char *nombre)
{
    VFS v;
    uint32_t pos, ino, liberados = 0;
    Inodo in;
    int rc = -1;

    if (vfs_abrir(&v, disco))
        return -1;

    int r = dir_buscar(&v, nombre, &pos, &ino);
    if (r < 0)
        goto fin;
    if (r == 0) {
        fprintf(stderr, "Error: no existe el archivo virtual '%s'\n", nombre);
        goto fin;
    }
    if (inodo_leer(&v, ino, &in))
        goto fin;
    if (!in.ocupado) {
        fprintf(stderr, "Error: el nodo-i %u de '%s' esta marcado como libre (disco corrupto)\n",
                ino, nombre);
        goto fin;
    }

    int rl = inodo_liberar_bloques(&v, &in, &liberados);
    Inodo vacio;
    Entrada e;
    memset(&vacio, 0, sizeof vacio);
    memset(&e, 0, sizeof e);
    if (inodo_escribir(&v, ino, &vacio) || bmp_inodo_liberar(&v, ino) ||
        dir_escribir(&v, pos, &e) || sb_guardar(&v))
        goto fin;

    printf("Borrado '%s' (nodo-i %u): %u bloques liberados (%u de datos + %u de indices)\n",
           nombre, ino, liberados, in.bloques, liberados >= in.bloques ? liberados - in.bloques : 0);
    rc = rl ? -1 : 0;
    if (rl)
        fprintf(stderr, "Aviso: se detectaron apuntadores invalidos durante la liberacion.\n");

fin:
    vfs_cerrar(&v);
    return rc;
}

int cmd_listar(const char *disco)
{
    VFS v;
    Entrada e;
    Inodo in;
    uint32_t archivos = 0;
    int rc = -1;

    if (vfs_abrir(&v, disco))
        return -1;

    printf("\n%-28s %-7s %14s %8s %9s  %s\n",
           "Nombre", "Nodo-i", "Tamano (bytes)", "B.datos", "B.indices", "Fecha de creacion");
    printf("------------------------------------------------------------------------------------------\n");

    for (uint32_t i = 0; i < v.sb.num_entradas; i++) {
        if (dir_leer(&v, i, &e))
            goto fin;
        if (e.nombre[0] == '\0')
            continue;
        if (inodo_leer(&v, e.inodo, &in))
            goto fin;

        char fecha[32] = "-";
        time_t t = (time_t)in.creado;
        struct tm *tm = localtime(&t);
        if (tm)
            strftime(fecha, sizeof fecha, "%Y-%m-%d %H:%M:%S", tm);

        printf("%-28s %-7u %14u %8u %9u  %s\n",
               e.nombre, e.inodo, in.tam_bytes, in.bloques, indices_para(in.bloques), fecha);
        archivos++;
    }
    if (archivos == 0)
        printf("(sin archivos)\n");

    uint32_t ino_libres, blq_libres;
    if (bmp_contar_libres_inodos(&v, &ino_libres) || bmp_contar_libres_datos(&v, &blq_libres))
        goto fin;

    uint64_t bytes_libres = (uint64_t)blq_libres * VFS_BLOQUE;
    printf("------------------------------------------------------------------------------------------\n");
    printf("Archivos          : %u\n", archivos);
    printf("Nodos-i           : %u libres / %u totales\n", ino_libres, v.sb.total_inodos);
    printf("Bloques de datos  : %u libres / %u totales (disco: %u bloques, %u de control)\n",
           blq_libres, v.sb.total_datos, v.sb.total_bloques, v.sb.ini_datos);
    printf("Espacio disponible: %llu bytes (%llu KB)\n",
           (unsigned long long)bytes_libres, (unsigned long long)(bytes_libres / 1024));

    if (ino_libres != v.sb.inodos_libres || blq_libres != v.sb.bloques_libres)
        fprintf(stderr, "Aviso: los contadores del superbloque (%u nodos-i, %u bloques) no coinciden "
                        "con los mapas de bits\n", v.sb.inodos_libres, v.sb.bloques_libres);
    rc = 0;

fin:
    vfs_cerrar(&v);
    return rc;
}
