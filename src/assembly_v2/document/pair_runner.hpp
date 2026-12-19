#pragma once

// Parallel loop over indices with per-thread private copies of shapes; shared by the
// interference check and the clearance check (docs/assembly/ASSEMBLY_DOCUMENT.md, section 6).

#include <BRepBuilderAPI_Copy.hxx>
#include <OSD_ThreadPool.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS_Shape.hxx>

#include <algorithm>
#include <cstddef>
#include <unordered_map>
#include <vector>

namespace bendcore::assembly_v2::detail {

// Параллельный перебор для проверки пересечений (docs/assembly/ASSEMBLY_DOCUMENT.md, раздел 6,
// «Параллельный расчёт»): индексы [0, count) на потоках пула OCCT по умолчанию
// (OSD_ThreadPool::DefaultPool(): в native — по числу ядер, в WebAssembly с pthreads —
// wasm::threadCount(), в однопоточной сборке — только вызывающий поток). Задания раздаются по
// одному (атомарный счётчик пула): тяжёлые пары не ждут друг друга. Вложенные параллельные
// алгоритмы OCCT (BOP, BRepExtrema) внутри задания не находят свободных потоков пула и считаются
// в потоке задания.
//
// privateShape(thread, shape) — копия формы (BRepBuilderAPI_Copy вместе с геометрией), одна на
// поток и форму: булева операция и расстояние одного потока не касаются топологии, которую в это
// время читает другой (экземпляры одной детали — общие TShape). Без параллельного запуска
// (thread = -1) копий нет — форма как есть.
class PairRunner {
public:
    explicit PairRunner(bool parallel) {
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
        parallel = false;  // WebAssembly without pthreads: no threads to start
#endif
        const occ::handle<OSD_ThreadPool>& pool = OSD_ThreadPool::DefaultPool();
        if (parallel && !pool.IsNull() && pool->NbThreads() > 1) pool_ = pool.get();
        copies_.resize(pool_ ? static_cast<std::size_t>(pool_->NbThreads()) : 0);
    }

    template <typename Fn>
    void forEach(std::size_t count, Fn&& fn) {
        if (count == 0) return;
        if (pool_ && count > 1) {
            OSD_ThreadPool::Launcher launcher(*pool_, static_cast<int>(std::min<std::size_t>(count, pool_->NbThreads())));
            if (launcher.NbThreads() > 1) {
                launcher.Perform(0, static_cast<int>(count),
                                 [&fn](int thread, int k) { fn(thread, static_cast<std::size_t>(k)); });
                return;
            }
        }
        for (std::size_t k = 0; k < count; ++k) fn(-1, k);
    }

    const TopoDS_Shape& privateShape(int thread, const TopoDS_Shape& shape) {
        if (thread < 0 || static_cast<std::size_t>(thread) >= copies_.size()) return shape;
        auto& mine = copies_[static_cast<std::size_t>(thread)];
        const auto [first, last] = mine.equal_range(shape.TShape().get());
        for (auto it = first; it != last; ++it)
            if (it->second.original.IsEqual(shape)) return it->second.copy;
        BRepBuilderAPI_Copy copy(shape, true, false);
        if (!copy.IsDone()) throw Standard_Failure("BRepBuilderAPI_Copy failed for a part of the interference check");
        return mine.emplace(shape.TShape().get(), Copied{shape, copy.Shape()})->second.copy;
    }

private:
    struct Copied {
        TopoDS_Shape original;  // держит TShape: адрес ключа не переиспользуется
        TopoDS_Shape copy;
    };
    OSD_ThreadPool* pool_ = nullptr;
    // По потоку: TShape исходной формы -> копии (одна на размещение и ориентацию).
    std::vector<std::unordered_multimap<const TopoDS_TShape*, Copied>> copies_;
};

}  // namespace bendcore::assembly_v2::detail
