
#ifndef VFS_H
#define VFS_H

#ifndef _FILE_OFFSET_BITS
#define _FILE_OFFSET_BITS 64
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdint.h>
#include <stdio.h>


#define VFS_BLOQUE              1024u                   
#define VFS_MAGIA               "VFS_INODE_ESCOM"        
#define VFS_NUM_INODOS          128u                 
#define VFS_NUM_DIRECTOS        10u
#define VFS_PTRS_BLOQUE         (VFS_BLOQUE / 4u)   
#define VFS_NOMBRE_MAX          27u                 
#define VFS_ENTRADA_TAM         32u
#define VFS_ENTRADAS_BLOQUE     (VFS_BLOQUE / VFS_ENTRADA_TAM)
#define VFS_BITS_BLOQUE         (VFS_BLOQUE * 8u)

#define VFS_MAX_BLOQUES_ARCHIVO (VFS_NUM_DIRECTOS + VFS_PTRS_BLOQUE + \
                                 VFS_PTRS_BLOQUE * VFS_PTRS_BLOQUE)
#define VFS_MAX_BYTES_ARCHIVO   ((uint64_t)VFS_MAX_BLOQUES_ARCHIVO * VFS_BLOQUE)

#define VFS_MIN_BLOQUES_DATOS   16u   
#define VFS_MAX_MB              1024u 

typedef struct {
    char     magia[16];
    uint32_t tam_bloque;         
    uint32_t total_bloques;      
    uint32_t total_inodos;     
    uint32_t inodos_libres;
    uint32_t bloques_libres;   
    uint32_t ini_bmp_inodos;      
    uint32_t ini_bmp_datos;
    uint32_t blq_bmp_datos;
    uint32_t ini_tabla_inodos;
    uint32_t blq_tabla_inodos;
    uint32_t ini_directorio;
    uint32_t blq_directorio;
    uint32_t num_entradas;
    uint32_t ini_datos;
    uint32_t total_datos;        
} Superbloque;

typedef struct {
    int64_t  creado;                    
    uint32_t ocupado;                            
    uint32_t tam_bytes;                  
    uint32_t bloques;                          
    uint32_t directos[VFS_NUM_DIRECTOS];
    uint32_t indirecto_simple;
    uint32_t indirecto_doble;
    uint32_t reservado;
} Inodo;

typedef struct {
    char     nombre[VFS_NOMBRE_MAX + 1];
    uint32_t inodo;
} Entrada;

_Static_assert(sizeof(Inodo) == 72, "Inodo debe medir 72 bytes");
_Static_assert(sizeof(Entrada) == VFS_ENTRADA_TAM, "Entrada debe medir 32 bytes");
_Static_assert(sizeof(Superbloque) <= VFS_BLOQUE, "Superbloque cabe en un bloque");


typedef struct {
    FILE       *f;
    Superbloque sb;
    uint32_t    hint_bmp;   
} VFS;

typedef struct {
    uint32_t simple[VFS_PTRS_BLOQUE];
    int      simple_ok;
    uint32_t l1[VFS_PTRS_BLOQUE];
    int      l1_ok;
    uint32_t l2[VFS_PTRS_BLOQUE];
    int64_t  l2_pos;       
} CacheIdx;

static inline int bit_get(const uint8_t *b, uint32_t i)   { return (b[i >> 3] >> (i & 7)) & 1; }
static inline void bit_set(uint8_t *b, uint32_t i)        { b[i >> 3] |= (uint8_t)(1u << (i & 7)); }
static inline void bit_clear(uint8_t *b, uint32_t i)      { b[i >> 3] &= (uint8_t)~(1u << (i & 7)); }

int  vfs_abrir(VFS *v, const char *ruta);
void vfs_cerrar(VFS *v);
int  blq_leer(VFS *v, uint32_t n, void *buf);
int  blq_escribir(VFS *v, uint32_t n, const void *buf);
int  sb_guardar(VFS *v);
int  ptr_datos_valido(const VFS *v, uint32_t blq);

int  bmp_inodo_asignar(VFS *v, uint32_t *ino);
int  bmp_inodo_liberar(VFS *v, uint32_t ino);
int  bmp_dato_asignar(VFS *v, uint32_t *blq);
int  bmp_dato_liberar(VFS *v, uint32_t blq);     
int  bmp_contar_libres_inodos(VFS *v, uint32_t *n);
int  bmp_contar_libres_datos(VFS *v, uint32_t *n);

int      inodo_leer(VFS *v, uint32_t n, Inodo *in);
int      inodo_escribir(VFS *v, uint32_t n, const Inodo *in);
uint32_t indices_para(uint32_t bloques_datos);   
int      inodo_liberar_bloques(VFS *v, const Inodo *in, uint32_t *liberados);
void     cache_init(CacheIdx *c);
int      inodo_bloque_logico(VFS *v, const Inodo *in, uint32_t i, CacheIdx *c, uint32_t *blq);

int  dir_leer(VFS *v, uint32_t pos, Entrada *e);
int  dir_escribir(VFS *v, uint32_t pos, const Entrada *e);
int  dir_buscar(VFS *v, const char *nombre, uint32_t *pos, uint32_t *ino); 
int  dir_buscar_libre(VFS *v, uint32_t *pos);                              
int cmd_formatear(const char *disco, uint32_t mb, int forzar);
int cmd_copiar(const char *modo, const char *disco, const char *origen, const char *destino);
int cmd_borrar(const char *disco, const char *nombre);
int cmd_listar(const char *disco);
#endif
