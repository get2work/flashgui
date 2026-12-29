#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <DirectXMath.h>

#include "drawing.h"
#include "handles.h"
#include "vec2.h"

namespace fgui {

	struct s_rect {
		int32_t left = 0;
		int32_t top = 0;
		int32_t right = 0;
		int32_t bottom = 0;

		// an empty overlap collapses to zero area, never an inverted rect
		s_rect intersect(const s_rect& o) const {
			s_rect r{ (std::max)(left, o.left), (std::max)(top, o.top), (std::min)(right, o.right), (std::min)(bottom, o.bottom) };
			r.right = (std::max)(r.right, r.left);
			r.bottom = (std::max)(r.bottom, r.top);
			return r;
		}

		bool empty() const { return right <= left || bottom <= top; }

		bool operator==(const s_rect& o) const { return left == o.left && top == o.top && right == o.right && bottom == o.bottom; }
		bool operator!=(const s_rect& o) const { return !(*this == o); }
	};

	// per-instance vertex data, the backends' input layouts mirror this byte for byte
	struct s_shape_instance {
		DirectX::XMFLOAT2 pos; // top-left of the shape's bounding box (unrotated)
		DirectX::XMFLOAT2 size; // extents of that box
		float rotation; // radians about the box centre, 0 for shapes that do not rotate
		float stroke_width; // outline / line width in pixels
		DirectX::XMFLOAT4 clr; // straight alpha rgba (0f-1f), the pixel shader premultiplies
		uint32_t shape_type; // c_renderer::shape_type, the shaders switch on the same numbers
		DirectX::XMFLOAT4 uv; // u0,v0,u1,v1 for text/images, triangle p1.xy p2.xy, rounded quad packed bottom.xy border.xy
		DirectX::XMFLOAT4 params; // line start.xy end.xy, triangle p3.xy, rounded quad radii clockwise from the top left

		s_shape_instance(vec2i _pos, vec2i _size, DirectX::XMFLOAT4 _clr, float _rotation = 0.f, float _stroke_width = 0.f, uint32_t _shape_type = 0, DirectX::XMFLOAT4 _uv = { 0.f, 0.f, 1.f, 1.f }, DirectX::XMFLOAT4 _params = { 0.f, 0.f, 0.f, 0.f })
			: pos(_pos),
			size(_size),
			rotation(_rotation),
			stroke_width(_stroke_width),
			clr(_clr),
			shape_type(_shape_type),
			uv(_uv),
			params(_params) {
		}
		s_shape_instance() : pos(0, 0), size(0, 0), rotation(0.f), stroke_width(0.f), clr(1.f, 1.f, 1.f, 1.f), shape_type(0), uv(0.f, 0.f, 1.f, 1.f), params(0.f, 0.f, 0.f, 0.f) {
		}
	};

	// a run of quads, or one paint instance for an indexed triangle list
	struct s_draw_cmd {
		texture_handle texture = 0;
		s_rect scissor;
		uint32_t first_instance = 0;
		uint32_t instance_count = 0;
		uint32_t first_index = 0;
		uint32_t index_count = 0;
	};

	// commands in paint order, indices absolute within vertices
	struct s_draw_list {
		std::vector<s_shape_instance> instances;
		std::vector<s_draw_cmd> cmds;
		std::vector<s_pointf> vertices;
		std::vector<uint32_t> indices;

		/*
		* @brief Packed upload offsets and total size in bytes, SIZE_MAX if beyond the 32-bit buffer limit.
		*/
		size_t vertex_offset() const noexcept { return byte_end(0, instances.size(), sizeof(s_shape_instance)); }
		size_t index_offset() const noexcept { return byte_end(vertex_offset(), vertices.size(), sizeof(s_pointf)); }
		size_t upload_bytes() const noexcept { return byte_end(index_offset(), indices.size(), sizeof(uint32_t)); }

		/*
		* @brief Check the index range before replay. Ordinary commands use the backend's unit quad.
		*/
		bool valid_indices(const s_draw_cmd& draw) const noexcept {
			if (!draw.index_count)
				return !draw.first_index;
			if (draw.texture || draw.instance_count != 1 || draw.first_instance >= instances.size() ||
				draw.first_index % 3 || draw.index_count % 3 || draw.first_index > indices.size() ||
				draw.index_count > indices.size() - draw.first_index || upload_bytes() == SIZE_MAX)
				return false;

			const auto& paint = instances[draw.first_instance];
			if (paint.shape_type != 9 || paint.pos.x != 0.f || paint.pos.y != 0.f ||
				paint.size.x != 1.f || paint.size.y != 1.f || paint.rotation != 0.f)
				return false;
			const size_t end = size_t(draw.first_index) + draw.index_count;
			for (size_t i = draw.first_index; i < end; ++i)
				if (indices[i] >= vertices.size())
					return false;
			return true;
		}

		// untextured quads never sample, so they can join a run with any texture
		void push(const s_shape_instance& instance, texture_handle texture, const s_rect& scissor) {
			open_command(texture, scissor);
			instances.push_back(instance);
			++cmds.back().instance_count;
		}

		/*
		* @param first - count instances outside of this list.
		* @brief The same as count calls of push.
		* @return The copies, for changes before the next draw.
		*/
		s_shape_instance* append(const s_shape_instance* first, uint32_t count, texture_handle texture, const s_rect& scissor) {
			open_command(texture, scissor);
			instances.insert(instances.end(), first, first + count);
			cmds.back().instance_count += count;
			return instances.data() + instances.size() - count;
		}

		void clear() {
			instances.clear();
			cmds.clear();
			vertices.clear();
			indices.clear();
		}

	private:
		static constexpr size_t byte_end(size_t offset, size_t count, size_t stride) noexcept {
			if (offset > UINT32_MAX || count > (UINT32_MAX - offset) / stride)
				return SIZE_MAX;
			return offset + count * stride;
		}

		void open_command(texture_handle texture, const s_rect& scissor) {
			if (!cmds.empty() && !cmds.back().index_count && cmds.back().scissor == scissor) {
				auto& last = cmds.back();
				if (!last.texture)
					last.texture = texture;
				if (!texture || last.texture == texture)
					return;
			}
			cmds.push_back({ texture, scissor, static_cast<uint32_t>(instances.size()), 0 });
		}
	};
}
