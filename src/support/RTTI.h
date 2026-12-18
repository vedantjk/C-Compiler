#pragma once
#include <cassert>
#include <memory>

namespace cc
{

template <class To, class From> bool isa(const From *p) { return p && To::classof(p->getKind()); }

template <class To, class From> bool isa(const std::shared_ptr<From> &p)
{
    return p && To::classof(p->getKind());
}

template <class To, class From> To *dyn_cast(From *p)
{
    return (p && To::classof(p->getKind())) ? static_cast<To *>(p) : nullptr;
}

template <class To, class From> const To *dyn_cast(const From *p)
{
    return (p && To::classof(p->getKind())) ? static_cast<const To *>(p) : nullptr;
}

template <class To, class From> To *dyn_cast(const std::shared_ptr<From> &p)
{
    return (p && To::classof(p->getKind())) ? static_cast<To *>(p.get()) : nullptr;
}

template <class To, class From> std::shared_ptr<To> dyn_pointer_cast(const std::shared_ptr<From> &p)
{
    return (p && To::classof(p->getKind())) ? std::static_pointer_cast<To>(p) : nullptr;
}

template <class To, class From> To *cast(From *p)
{
    assert(p && isa<To>(p));
    return static_cast<To *>(p);
}

template <class To, class From> const To *cast(const From *p)
{
    assert(p && isa<To>(p));
    return static_cast<const To *>(p);
}

template <class To, class From> To *cast(const std::shared_ptr<From> &p)
{
    assert(p && isa<To>(p));
    return static_cast<To *>(p.get());
}

} // namespace cc
