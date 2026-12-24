#pragma once
#include <algorithm>
#include <cstdint>
#include <vector>
#include <DirectXMath.h>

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

	// a run of instances sharing one texture and scissor
	struct s_draw_cmd {
		texture_handle texture = 0;
		s_rect scissor;
		uint32_t first_instance = 0;
		uint32_t instance_count = 0;
	};

	// one frame of draws: a single instance stream in submission order, split into commands only where the texture or scissor changes
	struct s_draw_list {
		std::vector<s_shape_instance> instances;
		std::vector<s_draw_cmd> cmds;

		// texture 0 means untextured: those shapes never sample, so they join whatever texture the current command binds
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
		}

	private:
		void open_command(texture_handle texture, const s_rect& scissor) {
			if (!cmds.empty() && cmds.back().scissor == scissor && cmds.back().texture == 0)
				cmds.back().texture = texture;

			if (cmds.empty() || cmds.back().scissor != scissor || (texture != 0 && cmds.back().texture != texture))
				cmds.push_back({ texture, scissor, static_cast<uint32_t>(instances.size()), 0 });
		}
	};
}
