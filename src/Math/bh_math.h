#ifndef BH_MATH_H
#define BH_MATH_H
#include <string.h>

#define BH_PI_F 3.14159265358979323846f

/* Recovered binary layouts. Names are ours; original source names are unknown. */
/* Current admitted source profile: x87 PC53/nearest, all exceptions masked;
   see bh_fp.h for explicit integration-boundary control support.
   Cross and transforms allow output==vector input with observed sequential
   stores; matrix multiply/inverse outputs must not overlap their inputs.
   Inverse operations assume an orthonormal basis for inverse semantics.
   NaN result class/status is tested; NaN payload/sign is not guaranteed. */
typedef struct BHVec3
{
    float x, y, z;
} BHVec3;

/* Index a component through the vector's contiguous binary representation. */
static __inline float bh_vec3_component(const BHVec3 *vector, unsigned int index)
{
    float value;
    memcpy(&value, (const unsigned char *)vector + index * sizeof(value), sizeof(value));
    return value;
}

static __inline void bh_vec3_set_component(BHVec3 *vector, unsigned int index, float value)
{
    memcpy((unsigned char *)vector + index * sizeof(value), &value, sizeof(value));
}

typedef struct BHMat34
{
    float m[3][4];
} BHMat34;

void bh_mat34_multiply(const BHMat34 *a, const BHMat34 *b, BHMat34 *out);
void bh_vec3_cross(const BHVec3 *a, const BHVec3 *b, BHVec3 *out);
int bh_vec3_normalize(BHVec3 *v);
int bh_vec3_normalize_to(const BHVec3 *v, BHVec3 *out);
void bh_mat34_transform_point(const BHMat34 *m, const BHVec3 *v, BHVec3 *out);
void bh_mat34_transform_direction(const BHMat34 *m, const BHVec3 *v, BHVec3 *out);
void bh_mat34_inverse_transform_point(const BHMat34 *m, const BHVec3 *v, BHVec3 *out);
void bh_mat34_translate_world(float x, float y, float z, BHMat34 *m);
void bh_mat34_translate_local(float x, float y, float z, BHMat34 *m);
void bh_mat34_inverse_rigid(const BHMat34 *m, BHMat34 *out);

#endif
