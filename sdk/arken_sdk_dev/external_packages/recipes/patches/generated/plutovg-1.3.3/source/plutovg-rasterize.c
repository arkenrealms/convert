/* Modified for arken_fmt_svg_v1 (arkenrealms/convert): coordinates are kept inside a guard band
   so fixed-point arithmetic cannot overflow; geometry inside the band is untouched. */
#include "plutovg-private.h"
#include "plutovg-utils.h"

#include "plutovg-ft-raster.h"
#include "plutovg-ft-stroker.h"

#include <limits.h>

void plutovg_span_buffer_init(plutovg_span_buffer_t* span_buffer)
{
    plutovg_array_init(span_buffer->spans);
    plutovg_span_buffer_reset(span_buffer);
}

void plutovg_span_buffer_init_rect(plutovg_span_buffer_t* span_buffer, int x, int y, int width, int height)
{
    plutovg_array_clear(span_buffer->spans);
    plutovg_array_ensure(span_buffer->spans, height);
    plutovg_span_t* spans = span_buffer->spans.data;
    for(int i = 0; i < height; i++) {
        spans[i].x = x;
        spans[i].y = y + i;
        spans[i].len = width;
        spans[i].coverage = 255;
    }

    span_buffer->x = x;
    span_buffer->y = y;
    span_buffer->w = width;
    span_buffer->h = height;
    span_buffer->spans.size = height;
}

void plutovg_span_buffer_reset(plutovg_span_buffer_t* span_buffer)
{
    plutovg_array_clear(span_buffer->spans);
    span_buffer->x = 0;
    span_buffer->y = 0;
    span_buffer->w = -1;
    span_buffer->h = -1;
}

void plutovg_span_buffer_destroy(plutovg_span_buffer_t* span_buffer)
{
    plutovg_array_destroy(span_buffer->spans);
}

void plutovg_span_buffer_copy(plutovg_span_buffer_t* span_buffer, const plutovg_span_buffer_t* source)
{
    plutovg_array_clear(span_buffer->spans);
    plutovg_array_append(span_buffer->spans, source->spans);
    span_buffer->x = source->x;
    span_buffer->y = source->y;
    span_buffer->w = source->w;
    span_buffer->h = source->h;
}

bool plutovg_span_buffer_contains(const plutovg_span_buffer_t* span_buffer, float x, float y)
{
    const int ix = (int)floorf(x);
    const int iy = (int)floorf(y);

    for(int i = 0; i < span_buffer->spans.size; i++) {
        plutovg_span_t* span = &span_buffer->spans.data[i];
        if(span->y != iy)
            continue;
        if(ix >= span->x && ix < (span->x + span->len)) {
            return true;
        }
    }

    return false;
}

static void plutovg_span_buffer_update_extents(plutovg_span_buffer_t* span_buffer)
{
    if(span_buffer->w != -1 && span_buffer->h != -1)
        return;
    if(span_buffer->spans.size == 0) {
        span_buffer->x = 0;
        span_buffer->y = 0;
        span_buffer->w = 0;
        span_buffer->h = 0;
        return;
    }

    plutovg_span_t* spans = span_buffer->spans.data;
    int x1 = INT_MAX;
    int y1 = spans[0].y;
    int x2 = 0;
    int y2 = spans[span_buffer->spans.size - 1].y;
    for(int i = 0; i < span_buffer->spans.size; i++) {
        if(spans[i].x < x1) x1 = spans[i].x;
        if(spans[i].x + spans[i].len > x2) x2 = spans[i].x + spans[i].len;
    }

    span_buffer->x = x1;
    span_buffer->y = y1;
    span_buffer->w = x2 - x1;
    span_buffer->h = y2 - y1 + 1;
}

void plutovg_span_buffer_extents(plutovg_span_buffer_t* span_buffer, plutovg_rect_t* extents)
{
    plutovg_span_buffer_update_extents(span_buffer);
    extents->x = span_buffer->x;
    extents->y = span_buffer->y;
    extents->w = span_buffer->w;
    extents->h = span_buffer->h;
}

void plutovg_span_buffer_intersect(plutovg_span_buffer_t* span_buffer, const plutovg_span_buffer_t* a, const plutovg_span_buffer_t* b)
{
    plutovg_span_buffer_reset(span_buffer);
    plutovg_array_ensure(span_buffer->spans, plutovg_max(a->spans.size, b->spans.size));

    plutovg_span_t* a_spans = a->spans.data;
    plutovg_span_t* a_end = a_spans + a->spans.size;

    plutovg_span_t* b_spans = b->spans.data;
    plutovg_span_t* b_end = b_spans + b->spans.size;
    while(a_spans < a_end && b_spans < b_end) {
        if(b_spans->y > a_spans->y) {
            ++a_spans;
            continue;
        }

        if(a_spans->y != b_spans->y) {
            ++b_spans;
            continue;
        }

        int ax1 = a_spans->x;
        int ax2 = ax1 + a_spans->len;
        int bx1 = b_spans->x;
        int bx2 = bx1 + b_spans->len;
        if(bx1 < ax1 && bx2 < ax1) {
            ++b_spans;
            continue;
        }

        if(ax1 < bx1 && ax2 < bx1) {
            ++a_spans;
            continue;
        }

        int x = plutovg_max(ax1, bx1);
        int len = plutovg_min(ax2, bx2) - x;
        if(len) {
            plutovg_array_ensure(span_buffer->spans, 1);
            plutovg_span_t* span = span_buffer->spans.data + span_buffer->spans.size;
            span->x = x;
            span->len = len;
            span->y = a_spans->y;
            span->coverage = (a_spans->coverage * b_spans->coverage) / 255;
            span_buffer->spans.size += 1;
        }

        if(ax2 < bx2) {
            ++a_spans;
        } else {
            ++b_spans;
        }
    }
}

#define ALIGN_SIZE(size) (((size) + 7ul) & ~7ul)
static PVG_FT_Outline* ft_outline_create(int points, int contours)
{
    size_t points_size = ALIGN_SIZE((points + contours) * sizeof(PVG_FT_Vector));
    size_t tags_size = ALIGN_SIZE((points + contours) * sizeof(char));
    size_t contours_size = ALIGN_SIZE(contours * sizeof(int));
    size_t contours_flag_size = ALIGN_SIZE(contours * sizeof(char));
    PVG_FT_Outline* outline = malloc(points_size + tags_size + contours_size + contours_flag_size + sizeof(PVG_FT_Outline));

    PVG_FT_Byte* outline_data = (PVG_FT_Byte*)(outline + 1);
    outline->points = (PVG_FT_Vector*)(outline_data);
    outline->tags = (char*)(outline_data + points_size);
    outline->contours = (int*)(outline_data + points_size + tags_size);
    outline->contours_flag = (char*)(outline_data + points_size + tags_size + contours_size);
    outline->n_points = 0;
    outline->n_contours = 0;
    outline->flags = 0x0;
    return outline;
}

static void ft_outline_destroy(PVG_FT_Outline* outline)
{
    free(outline);
}

#define FT_COORD(x) (PVG_FT_Pos)(roundf(x * 64))
static void ft_outline_move_to(PVG_FT_Outline* ft, float x, float y)
{
    ft->points[ft->n_points].x = FT_COORD(x);
    ft->points[ft->n_points].y = FT_COORD(y);
    ft->tags[ft->n_points] = PVG_FT_CURVE_TAG_ON;
    if(ft->n_points) {
        ft->contours[ft->n_contours] = ft->n_points - 1;
        ft->n_contours++;
    }

    ft->contours_flag[ft->n_contours] = 1;
    ft->n_points++;
}

static void ft_outline_line_to(PVG_FT_Outline* ft, float x, float y)
{
    ft->points[ft->n_points].x = FT_COORD(x);
    ft->points[ft->n_points].y = FT_COORD(y);
    ft->tags[ft->n_points] = PVG_FT_CURVE_TAG_ON;
    ft->n_points++;
}

static void ft_outline_cubic_to(PVG_FT_Outline* ft, float x1, float y1, float x2, float y2, float x3, float y3)
{
    ft->points[ft->n_points].x = FT_COORD(x1);
    ft->points[ft->n_points].y = FT_COORD(y1);
    ft->tags[ft->n_points] = PVG_FT_CURVE_TAG_CUBIC;
    ft->n_points++;

    ft->points[ft->n_points].x = FT_COORD(x2);
    ft->points[ft->n_points].y = FT_COORD(y2);
    ft->tags[ft->n_points] = PVG_FT_CURVE_TAG_CUBIC;
    ft->n_points++;

    ft->points[ft->n_points].x = FT_COORD(x3);
    ft->points[ft->n_points].y = FT_COORD(y3);
    ft->tags[ft->n_points] = PVG_FT_CURVE_TAG_ON;
    ft->n_points++;
}

static void ft_outline_close(PVG_FT_Outline* ft)
{
    ft->contours_flag[ft->n_contours] = 0;
    int index = ft->n_contours ? ft->contours[ft->n_contours - 1] + 1 : 0;
    if(index == ft->n_points)
        return;
    ft->points[ft->n_points].x = ft->points[index].x;
    ft->points[ft->n_points].y = ft->points[index].y;
    ft->tags[ft->n_points] = PVG_FT_CURVE_TAG_ON;
    ft->n_points++;
}

static void ft_outline_end(PVG_FT_Outline* ft)
{
    if(ft->n_points) {
        ft->contours[ft->n_contours] = ft->n_points - 1;
        ft->n_contours++;
    }
}

static PVG_FT_Outline* ft_outline_convert_stroke(const plutovg_path_t* path, const plutovg_matrix_t* matrix, const plutovg_stroke_data_t* stroke_data);

/* Guard band in device pixels. Surfaces are at most 32767 pixels wide or high. */
#define GUARD_BAND 32768.0
#define STROKE_BAND ((PVG_FT_Pos)(131072 * 64))

static inline double finite_or_zero(double v)
{
    return (v > -1e30 && v < 1e30) ? v : (v >= 1e30 ? 1e30 : (v <= -1e30 ? -1e30 : 0.0));
}

static bool path_exceeds_guard_band(const plutovg_path_t* path, const plutovg_matrix_t* matrix)
{
    plutovg_path_iterator_t it;
    plutovg_path_iterator_init(&it, path);
    plutovg_point_t points[3];
    while(plutovg_path_iterator_has_next(&it)) {
        int count = plutovg_path_iterator_next(&it, points) == PLUTOVG_PATH_COMMAND_CUBIC_TO ? 3 : 1;
        plutovg_matrix_map_points(matrix, points, points, count);
        for(int i = 0; i < count; i++) {
            if(!(points[i].x >= -GUARD_BAND && points[i].x <= GUARD_BAND && points[i].y >= -GUARD_BAND && points[i].y <= GUARD_BAND)) {
                return true;
            }
        }
    }

    return false;
}

typedef struct {
    plutovg_path_t* path;
    double x;
    double y;
} guard_clipper_t;

static inline float guard_clamp(double v)
{
    return (float)(v < -GUARD_BAND ? -GUARD_BAND : (v > GUARD_BAND ? GUARD_BAND : v));
}

/* Projects the segment onto the guard band: the part inside is exact, the part
   outside follows the border, which keeps winding and coverage inside correct. */
static void guard_line_to(guard_clipper_t* clipper, double x, double y)
{
    double ts[4];
    int nts = 0;
    const double dx = x - clipper->x;
    const double dy = y - clipper->y;
    for(int i = 0; i < 4; i++) {
        const double d = i < 2 ? dx : dy;
        if(d == 0.0)
            continue;
        const double edge = (i & 1) ? GUARD_BAND : -GUARD_BAND;
        const double t = (edge - (i < 2 ? clipper->x : clipper->y)) / d;
        if(!(t > 0.0 && t < 1.0))
            continue;
        int j = nts++;
        while(j > 0 && ts[j - 1] > t) {
            ts[j] = ts[j - 1];
            --j;
        }

        ts[j] = t;
    }

    for(int i = 0; i < nts; i++)
        plutovg_path_line_to(clipper->path, guard_clamp(clipper->x + ts[i] * dx), guard_clamp(clipper->y + ts[i] * dy));
    plutovg_path_line_to(clipper->path, guard_clamp(x), guard_clamp(y));
    clipper->x = x;
    clipper->y = y;
}

/* Halves the curve until each piece is inside the band, beyond one side of it, or
   2^-16 of the original; at most a few pieces per level cross the border. */
static void guard_cubic_to(guard_clipper_t* clipper, const double c[8], int depth)
{
    bool inside = true;
    bool left = true, right = true, above = true, below = true;
    for(int i = 0; i < 4; i++) {
        const double x = c[2 * i];
        const double y = c[2 * i + 1];
        inside = inside && fabs(x) <= GUARD_BAND && fabs(y) <= GUARD_BAND;
        left = left && x < -GUARD_BAND;
        right = right && x > GUARD_BAND;
        above = above && y < -GUARD_BAND;
        below = below && y > GUARD_BAND;
    }

    if(inside) {
        plutovg_path_cubic_to(clipper->path, (float)c[2], (float)c[3], (float)c[4], (float)c[5], (float)c[6], (float)c[7]);
        clipper->x = c[6];
        clipper->y = c[7];
        return;
    }

    if(left || right || above || below || depth == 16) {
        guard_line_to(clipper, c[6], c[7]);
        return;
    }

    double first[8], second[8];
    for(int i = 0; i < 2; i++) {
        const double ab = (c[i] + c[2 + i]) * 0.5;
        const double bc = (c[2 + i] + c[4 + i]) * 0.5;
        const double cd = (c[4 + i] + c[6 + i]) * 0.5;
        const double abc = (ab + bc) * 0.5;
        const double bcd = (bc + cd) * 0.5;
        const double mid = (abc + bcd) * 0.5;
        first[i] = c[i];
        first[2 + i] = ab;
        first[4 + i] = abc;
        first[6 + i] = second[i] = mid;
        second[2 + i] = bcd;
        second[4 + i] = cd;
        second[6 + i] = c[6 + i];
    }

    guard_cubic_to(clipper, first, depth + 1);
    guard_cubic_to(clipper, second, depth + 1);
}

static plutovg_path_t* path_clip_to_guard_band(const plutovg_path_t* path, const plutovg_matrix_t* matrix)
{
    guard_clipper_t clipper = {plutovg_path_create(), 0.0, 0.0};
    plutovg_path_iterator_t it;
    plutovg_path_iterator_init(&it, path);
    plutovg_point_t points[3];
    while(plutovg_path_iterator_has_next(&it)) {
        const plutovg_path_command_t command = plutovg_path_iterator_next(&it, points);
        const int count = command == PLUTOVG_PATH_COMMAND_CUBIC_TO ? 3 : 1;
        double p[6];
        for(int i = 0; i < count; i++) {
            const double x = points[i].x;
            const double y = points[i].y;
            p[2 * i + 0] = finite_or_zero(matrix->a * x + matrix->c * y + matrix->e);
            p[2 * i + 1] = finite_or_zero(matrix->b * x + matrix->d * y + matrix->f);
        }

        switch(command) {
        case PLUTOVG_PATH_COMMAND_MOVE_TO:
            plutovg_path_move_to(clipper.path, guard_clamp(p[0]), guard_clamp(p[1]));
            clipper.x = p[0];
            clipper.y = p[1];
            break;
        case PLUTOVG_PATH_COMMAND_LINE_TO:
            guard_line_to(&clipper, p[0], p[1]);
            break;
        case PLUTOVG_PATH_COMMAND_CUBIC_TO: {
            const double x0 = clipper.x;
            const double y0 = clipper.y;
            const double curve[8] = {x0, y0, p[0], p[1], p[2], p[3], p[4], p[5]};
            guard_cubic_to(&clipper, curve, 0);
            break;
        }
        case PLUTOVG_PATH_COMMAND_CLOSE:
            guard_line_to(&clipper, p[0], p[1]);
            plutovg_path_close(clipper.path);
            break;
        }
    }

    return clipper.path;
}

static PVG_FT_Outline* ft_outline_convert(const plutovg_path_t* path, const plutovg_matrix_t* matrix, const plutovg_stroke_data_t* stroke_data)
{
    if(stroke_data) {
        return ft_outline_convert_stroke(path, matrix, stroke_data);
    }

    if(path_exceeds_guard_band(path, matrix)) {
        const plutovg_matrix_t identity = {1, 0, 0, 1, 0, 0};
        plutovg_path_t* clipped = path_clip_to_guard_band(path, matrix);
        PVG_FT_Outline* clipped_outline = ft_outline_convert(clipped, &identity, NULL);
        plutovg_path_destroy(clipped);
        return clipped_outline;
    }

    plutovg_path_iterator_t it;
    plutovg_path_iterator_init(&it, path);

    plutovg_point_t points[3];
    PVG_FT_Outline* outline = ft_outline_create(path->num_points, path->num_contours);
    while(plutovg_path_iterator_has_next(&it)) {
        switch(plutovg_path_iterator_next(&it, points)) {
        case PLUTOVG_PATH_COMMAND_MOVE_TO:
            plutovg_matrix_map_points(matrix, points, points, 1);
            ft_outline_move_to(outline, points[0].x, points[0].y);
            break;
        case PLUTOVG_PATH_COMMAND_LINE_TO:
            plutovg_matrix_map_points(matrix, points, points, 1);
            ft_outline_line_to(outline, points[0].x, points[0].y);
            break;
        case PLUTOVG_PATH_COMMAND_CUBIC_TO:
            plutovg_matrix_map_points(matrix, points, points, 3);
            ft_outline_cubic_to(outline, points[0].x, points[0].y, points[1].x, points[1].y, points[2].x, points[2].y);
            break;
        case PLUTOVG_PATH_COMMAND_CLOSE:
            ft_outline_close(outline);
            break;
        }
    }

    ft_outline_end(outline);
    return outline;
}

static PVG_FT_Outline* ft_outline_convert_dash(const plutovg_path_t* path, const plutovg_matrix_t* matrix, const plutovg_stroke_dash_t* stroke_dash)
{
    if(stroke_dash->array.size == 0)
        return ft_outline_convert(path, matrix, NULL);
    plutovg_path_t* dashed = plutovg_path_clone_dashed(path, stroke_dash->offset, stroke_dash->array.data, stroke_dash->array.size);
    PVG_FT_Outline* outline = ft_outline_convert(dashed, matrix, NULL);
    plutovg_path_destroy(dashed);
    return outline;
}

static PVG_FT_Outline* ft_outline_convert_stroke(const plutovg_path_t* path, const plutovg_matrix_t* matrix, const plutovg_stroke_data_t* stroke_data)
{
    /* The stroker works on a uniformly scaled path. Under any other transform the path is
       stroked in user space (scaled for precision, with the device origin moved to zero)
       and the finished outline is transformed. */
    plutovg_matrix_t stroke_matrix;
    double post[4] = {1, 0, 0, 1};
    bool transform_outline = false;
    {
        const double a = matrix->a, b = matrix->b, c = matrix->c, d = matrix->d;
        const double tolerance = 1e-3 * (fabs(a) + fabs(b) + fabs(c) + fabs(d));
        const bool rotation = fabs(a - d) <= tolerance && fabs(b + c) <= tolerance;
        const bool reflection = fabs(a + d) <= tolerance && fabs(b - c) <= tolerance;
        const double determinant = a * d - b * c;
        const double uniform = fmax(hypot(a, b), hypot(c, d));
        if(!rotation && !reflection && uniform > 0.0 && uniform < 1e15 && fabs(determinant) > 1e-9 * uniform * uniform) {
            const double e = matrix->e, f = matrix->f;
            const double x0 = (c * f - d * e) / determinant;
            const double y0 = (b * e - a * f) / determinant;
            plutovg_matrix_init(&stroke_matrix, (float)uniform, 0.f, 0.f, (float)uniform, (float)(-x0 * uniform), (float)(-y0 * uniform));
            post[0] = a / uniform;
            post[1] = b / uniform;
            post[2] = c / uniform;
            post[3] = d / uniform;
            matrix = &stroke_matrix;
            transform_outline = true;
        }
    }

    double scale_x = sqrt(matrix->a * matrix->a + matrix->b * matrix->b);
    double scale_y = sqrt(matrix->c * matrix->c + matrix->d * matrix->d);

    double scale = hypot(scale_x, scale_y) / PLUTOVG_SQRT2;
    double width = stroke_data->style.width * scale;

    width = finite_or_zero(width);
    width = plutovg_clamp(width, 0.0, 2.0 * GUARD_BAND);
    double miter_limit = finite_or_zero(stroke_data->style.miter_limit);
    miter_limit = plutovg_clamp(miter_limit, 0.0, 16384.0);

    PVG_FT_Fixed ftWidth = (PVG_FT_Fixed)(width * 0.5 * (1 << 6));
    PVG_FT_Fixed ftMiterLimit = (PVG_FT_Fixed)(miter_limit * (1 << 16));

    PVG_FT_Stroker_LineCap ftCap;
    switch(stroke_data->style.cap) {
    case PLUTOVG_LINE_CAP_SQUARE:
        ftCap = PVG_FT_STROKER_LINECAP_SQUARE;
        break;
    case PLUTOVG_LINE_CAP_ROUND:
        ftCap = PVG_FT_STROKER_LINECAP_ROUND;
        break;
    default:
        ftCap = PVG_FT_STROKER_LINECAP_BUTT;
        break;
    }

    PVG_FT_Stroker_LineJoin ftJoin;
    switch(stroke_data->style.join) {
    case PLUTOVG_LINE_JOIN_BEVEL:
        ftJoin = PVG_FT_STROKER_LINEJOIN_BEVEL;
        break;
    case PLUTOVG_LINE_JOIN_ROUND:
        ftJoin = PVG_FT_STROKER_LINEJOIN_ROUND;
        break;
    default:
        ftJoin = PVG_FT_STROKER_LINEJOIN_MITER_FIXED;
        break;
    }

    PVG_FT_Stroker stroker;
    PVG_FT_Stroker_New(&stroker);
    PVG_FT_Stroker_Set(stroker, ftWidth, ftCap, ftJoin, ftMiterLimit);

    PVG_FT_Outline* outline = ft_outline_convert_dash(path, matrix, &stroke_data->dash);
    PVG_FT_Stroker_ParseOutline(stroker, outline);

    PVG_FT_UInt points;
    PVG_FT_UInt contours;
    PVG_FT_Stroker_GetCounts(stroker, &points, &contours);

    PVG_FT_Outline* stroke_outline = ft_outline_create(points, contours);
    PVG_FT_Stroker_Export(stroker, stroke_outline);
    for(int i = 0; i < stroke_outline->n_points; i++) {
        PVG_FT_Vector* point = &stroke_outline->points[i];
        if(transform_outline) {
            const double x = (double)point->x;
            const double y = (double)point->y;
            point->x = (PVG_FT_Pos)lround(plutovg_clamp(post[0] * x + post[2] * y, -1e15, 1e15));
            point->y = (PVG_FT_Pos)lround(plutovg_clamp(post[1] * x + post[3] * y, -1e15, 1e15));
        }

        point->x = plutovg_clamp(point->x, -STROKE_BAND, STROKE_BAND);
        point->y = plutovg_clamp(point->y, -STROKE_BAND, STROKE_BAND);
    }

    PVG_FT_Stroker_Done(stroker);
    ft_outline_destroy(outline);
    return stroke_outline;
}

static void spans_generation_callback(int count, const PVG_FT_Span* spans, void* user)
{
    plutovg_span_buffer_t* span_buffer = (plutovg_span_buffer_t*)(user);
    plutovg_array_append_data(span_buffer->spans, spans, count);
}

void plutovg_rasterize(plutovg_span_buffer_t* span_buffer, const plutovg_path_t* path, const plutovg_matrix_t* matrix, const plutovg_rect_t* clip_rect, const plutovg_stroke_data_t* stroke_data, plutovg_fill_rule_t winding)
{
    PVG_FT_Outline* outline = ft_outline_convert(path, matrix, stroke_data);
    if(stroke_data) {
        outline->flags = PVG_FT_OUTLINE_NONE;
    } else {
        switch(winding) {
        case PLUTOVG_FILL_RULE_EVEN_ODD:
            outline->flags = PVG_FT_OUTLINE_EVEN_ODD_FILL;
            break;
        default:
            outline->flags = PVG_FT_OUTLINE_NONE;
            break;
        }
    }

    PVG_FT_Raster_Params params;
    params.flags = PVG_FT_RASTER_FLAG_DIRECT | PVG_FT_RASTER_FLAG_AA;
    params.gray_spans = spans_generation_callback;
    params.user = span_buffer;
    params.source = outline;
    if(clip_rect) {
        params.flags |= PVG_FT_RASTER_FLAG_CLIP;
        params.clip_box.xMin = (PVG_FT_Pos)clip_rect->x;
        params.clip_box.yMin = (PVG_FT_Pos)clip_rect->y;
        params.clip_box.xMax = (PVG_FT_Pos)(clip_rect->x + clip_rect->w);
        params.clip_box.yMax = (PVG_FT_Pos)(clip_rect->y + clip_rect->h);
    }

    plutovg_span_buffer_reset(span_buffer);
    PVG_FT_Raster_Render(&params);
    ft_outline_destroy(outline);
}
