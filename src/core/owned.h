#ifndef SCEMU_OWNED_H
#define SCEMU_OWNED_H

#include <cstddef>
#include <memory>
#include <type_traits>
#include <utility>

namespace scemu::core
{

/* A move-only owner that is one raw pointer and nothing else, so a class holding it stays standard layout and
 * the compiled code and the state read it as a plain pointer.  std::unique_ptr is not standard layout in
 * libstdc++ as Clang reads it. */
template <class T, class Free = std::default_delete<T>> class Owned
{
public:
	using element_type = std::remove_extent_t<T>;

	Owned() = default;
	Owned(std::nullptr_t) {}
	explicit Owned(element_type *p) : ptr(p) {}
	Owned(const Owned &) = delete;
	Owned &operator=(const Owned &) = delete;
	Owned(Owned &&o) noexcept : ptr(o.release()) {}
	Owned &operator=(Owned &&o) noexcept
	{
		reset(o.release());
		return *this;
	}
	Owned &operator=(std::nullptr_t)
	{
		reset();
		return *this;
	}
	~Owned() { reset(); }

	element_type *get() const { return ptr; }
	element_type *release()
	{
		element_type *p = ptr;
		ptr = nullptr;
		return p;
	}
	void reset(element_type *p = nullptr)
	{
		element_type *old = ptr;
		ptr = p;
		if (old)
			Free()(old);
	}
	void swap(Owned &o) { std::swap(ptr, o.ptr); }
	explicit operator bool() const { return ptr != nullptr; }
	element_type &operator[](size_t i) const requires std::is_array_v<T> { return ptr[i]; }
	element_type &operator*() const requires(!std::is_array_v<T>) { return *ptr; }
	element_type *operator->() const requires(!std::is_array_v<T>) { return ptr; }
	friend bool operator==(const Owned &a, std::nullptr_t) { return a.ptr == nullptr; }

private:
	element_type *ptr = nullptr;
};

}

#endif
