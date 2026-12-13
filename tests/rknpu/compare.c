/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "qemu/osdep.h"
#include <math.h>
#include "qemu/bswap.h"
#include "qobject/qbool.h"
#include "qobject/qlist.h"
#include "qobject/qnum.h"
#include "qobject/qstring.h"
#include "difftest.h"

bool rknpu_compare_parse(QDict *dict, RknpuCompare *rule, Error **errp)
{
    static const struct {
        const char *name;
        unsigned size;
    } types[] = {
        { "bytes", 1 }, { "u8", 1 }, { "i8", 1 },
        { "u16", 2 }, { "i16", 2 }, { "u32", 4 }, { "i32", 4 },
        { "u64", 8 }, { "i64", 8 },
        { "f16", 2 }, { "f32", 4 }, { "f64", 8 },
    };
    const char *type = dict ? qdict_get_try_str(dict, "type") : NULL;
    QNum *atol = dict ? qobject_to(QNum, qdict_get(dict, "atol")) : NULL;
    QNum *rtol = dict ? qobject_to(QNum, qdict_get(dict, "rtol")) : NULL;
    QBool *nan = dict ? qobject_to(QBool, qdict_get(dict, "equal_nan")) : NULL;

    if (dict && ((qdict_haskey(dict, "type") && !type) ||
                 (qdict_haskey(dict, "atol") && !atol) ||
                 (qdict_haskey(dict, "rtol") && !rtol) ||
                 (qdict_haskey(dict, "equal_nan") && !nan))) {
        error_setg(errp, "invalid comparison rule");
        return false;
    }
    *rule = (RknpuCompare) {
        .atol = atol ? qnum_get_double(atol) : 0,
        .rtol = rtol ? qnum_get_double(rtol) : 0,
        .equal_nan = nan && qbool_get_bool(nan),
    };
    for (unsigned i = 0; i < G_N_ELEMENTS(types); i++) {
        if (!strcmp(type ? type : "bytes", types[i].name)) {
            rule->type = types[i].name;
            rule->size = types[i].size;
            rule->floating = rule->type[0] == 'f';
            rule->sign = rule->type[0] == 'i';
            break;
        }
    }
    if (!rule->size || !isfinite(rule->atol) || !isfinite(rule->rtol) ||
        rule->atol < 0 || rule->rtol < 0 ||
        (!rule->floating && (rule->atol || rule->rtol))) {
        error_setg(errp, "invalid comparison type or tolerance");
        return false;
    }
    return true;
}

static uint64_t read_integer(const uint8_t *p, unsigned size)
{
    switch (size) {
    case 1:
        return *p;
    case 2:
        return lduw_le_p(p);
    case 4:
        return (uint32_t)ldl_le_p(p);
    case 8:
        return ldq_le_p(p);
    default:
        g_assert_not_reached();
    }
}

static double read_float(const uint8_t *p, unsigned size)
{
    if (size == 2) {
        uint16_t bits = lduw_le_p(p);
        unsigned exp = (bits >> 10) & 31, frac = bits & 1023;
        double value = exp == 31 ? (frac ? NAN : INFINITY) :
                       exp == 0 ? ldexp(frac, -24) :
                                  ldexp(1024 + frac, (int)exp - 25);
        return bits & 0x8000 ? -value : value;
    }
    if (size == 4) {
        uint32_t bits = ldl_le_p(p);
        float value;
        memcpy(&value, &bits, sizeof(value));
        return value;
    } else {
        uint64_t bits = ldq_le_p(p);
        double value;
        memcpy(&value, &bits, sizeof(value));
        return value;
    }
}

static QObject *json_float(double value)
{
    if (!isfinite(value)) {
        return QOBJECT(qstring_from_str(isnan(value) ? "nan" :
                                       value < 0 ? "-inf" : "inf"));
    }
    return QOBJECT(qnum_from_double(value));
}

static QObject *json_integer(uint64_t bits, const RknpuCompare *rule)
{
    if (rule->sign) {
        /* Sign extension without shifting a signed value. */
        uint64_t sign = UINT64_C(1) << (rule->size * 8 - 1);
        return QOBJECT(qnum_from_int((bits ^ sign) - sign));
    }
    return QOBJECT(qnum_from_uint(bits));
}

QDict *rknpu_compare(const void *actual, const void *expected, size_t size,
                    const RknpuCompare *rule)
{
    const uint8_t *a = actual, *e = expected;
    uint64_t mismatches = 0, max_int = 0, max_index = 0;
    double max_abs = 0, max_rel = 0;
    QDict *result = qdict_new();
    QList *differences = qlist_new();

    g_assert(size && size % rule->size == 0);
    for (size_t off = 0; off < size; off += rule->size) {
        double error, relative;
        bool matches;
        QObject *av = NULL, *ev = NULL;

        if (rule->floating) {
            double x = read_float(a + off, rule->size);
            double y = read_float(e + off, rule->size);
            matches = x == y || (rule->equal_nan && isnan(x) && isnan(y));
            if (matches) {
                error = relative = 0;
            } else if (!isfinite(x) || !isfinite(y)) {
                error = relative = INFINITY;
            } else {
                error = fabs(x - y);
                relative = y ? error / fabs(y) : INFINITY;
                matches = error <= rule->atol + rule->rtol * fabs(y);
            }
            if (error > max_abs) {
                max_abs = error;
                max_index = off / rule->size;
            }
            if (!matches && mismatches < 8) {
                av = json_float(x);
                ev = json_float(y);
            }
        } else {
            uint64_t x = read_integer(a + off, rule->size);
            uint64_t y = read_integer(e + off, rule->size);
            uint64_t sign = rule->sign ?
                            UINT64_C(1) << (rule->size * 8 - 1) : 0;
            uint64_t sx = x ^ sign, sy = y ^ sign;
            uint64_t delta = sx > sy ? sx - sy : sy - sx;
            uint64_t magnitude = (y & sign) ?
                                 (~y + 1) & (UINT64_MAX >>
                                             (64 - rule->size * 8)) : y;
            matches = x == y;
            error = delta;
            relative = !delta ? 0 : magnitude ? error / magnitude : INFINITY;
            if (delta > max_int) {
                max_int = delta;
                max_index = off / rule->size;
            }
            if (!matches && mismatches < 8) {
                av = json_integer(x, rule);
                ev = json_integer(y, rule);
            }
        }
        max_rel = MAX(max_rel, relative);
        if (!matches && ++mismatches <= 8) {
            QDict *diff = qdict_new();
            qdict_put_int(diff, "element", off / rule->size);
            qdict_put_int(diff, "byte_offset", off);
            qdict_put_obj(diff, "actual", av);
            qdict_put_obj(diff, "expected", ev);
            qlist_append(differences, diff);
        }
    }
    qdict_put_str(result, "result", mismatches ? "FAIL" : "PASS");
    qdict_put_str(result, "type", rule->type);
    qdict_put_int(result, "elements", size / rule->size);
    qdict_put_int(result, "mismatches", mismatches);
    qdict_put_obj(result, "max_abs_error", rule->floating ?
                  json_float(max_abs) :
                  QOBJECT(qnum_from_uint(max_int)));
    qdict_put_obj(result, "max_rel_error", json_float(max_rel));
    qdict_put_int(result, "max_abs_index", max_index);
    qdict_put_obj(result, "atol", json_float(rule->atol));
    qdict_put_obj(result, "rtol", json_float(rule->rtol));
    qdict_put(result, "differences", differences);
    return result;
}
