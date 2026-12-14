/******************************************************************************
 * Copyright (C) 2025 Rebecca Pelke                                           *
 * All Rights Reserved                                                        *
 *                                                                            *
 * This work is licensed under the terms described in the LICENSE file        *
 * found in the root directory of this source tree.                           *
 ******************************************************************************/
#include "mapping/int_mapper/int_i.h"
#include "helper/config.h"
#include <algorithm>
#include <execution>

namespace nq {

MapperIntI::MapperIntI() :
    vd_p_(CFG.capacity().n, 0),
    vd_m_(CFG.capacity().n, 0),
    tmp_out_int_(CFG.state_columns(), 0),
    tmp_out_fp_(CFG.state_columns(), 0.0),
    vd_slice_(CFG.capacity().n, 0),
    Mapper(properties_of(CFG.m_mode)) {}

MapperIntI::~MapperIntI() {}

void MapperIntI::d_write(const int32_t *mat, int32_t m_matrix,
                         int32_t n_matrix) {
    d_write_diff(mat, m_matrix, n_matrix);
}

void MapperIntI::a_write(int32_t m_matrix, int32_t n_matrix) {
    a_write_p_m(m_matrix, n_matrix);

    // Set conductance matrix of parasitic solver
    if (CFG.parasitics) {
        par_solver_->set_conductance_matrix(ia_p_, ia_m_, CFG.state_columns(),
                                            CFG.capacity().n);
    }
}

void MapperIntI::d_mvm(int32_t *res, const int32_t *vec, const int32_t *mat,
                       int32_t m_matrix, int32_t n_matrix) {
    // The splitted matrix is of size CFG.SPLITsize*M x N (CFG.SPLITsize values
    // per original matrix value) Two matrices exist: gd+ (gd_p_) and gd-
    // (gd_m_) The input is also split into positive and negative values
    const std::vector<uint32_t> &split = CFG.SPLIT;
    const uint32_t tmp_size = m_matrix * split.size();
    std::fill(tmp_out_int_.begin(), tmp_out_int_.end(), 0);

    for (size_t n = 0; n < n_matrix; ++n) {
        if (vec[n] >= 0) {
            vd_p_[n] = vec[n];
            vd_m_[n] = 0;
        } else {
            vd_p_[n] = 0;
            vd_m_[n] = -vec[n];
        }
    }

    for (size_t t_m = 0; t_m < tmp_size; ++t_m) {
        for (size_t n = 0; n < n_matrix; ++n) {
            tmp_out_int_[t_m] += (gd_p_[t_m][n] - gd_m_[t_m][n]) * vd_p_[n];
        }
    }

    for (size_t m = 0; m < m_matrix; ++m) {
        for (size_t s = 0; s < split.size(); ++s) {
            res[m] += tmp_out_int_[m * split.size() + s] << shift_[s];
        }
    }

    std::fill(tmp_out_int_.begin(), tmp_out_int_.end(), 0);

    for (size_t t_m = 0; t_m < tmp_size; ++t_m) {
        for (size_t n = 0; n < n_matrix; ++n) {
            tmp_out_int_[t_m] += (gd_m_[t_m][n] - gd_p_[t_m][n]) * vd_m_[n];
        }
    }

    for (size_t m = 0; m < m_matrix; ++m) {
        for (size_t s = 0; s < split.size(); ++s) {
            res[m] += tmp_out_int_[m * split.size() + s] << shift_[s];
        }
    }
}

void MapperIntI::a_mvm(int32_t *res, const int32_t *vec, const int32_t *mat,
                       int32_t m_matrix, int32_t n_matrix, const char *l_name) {
    // The splitted matrix is of size CFG.SPLITsize*M x N (CFG.SPLITsize values
    // per original matrix value) Two matrices exist: ia+ (ia_p_) and ia-
    // (ia_m_).
    const std::vector<uint32_t> &split = CFG.SPLIT;
    const uint32_t tmp_size = m_matrix * split.size();
    std::fill(tmp_out_fp_.begin(), tmp_out_fp_.end(), 0);

    for (size_t n = 0; n < n_matrix; ++n) {
        if (vec[n] >= 0) {
            vd_p_[n] = vec[n];
            vd_m_[n] = 0;
        } else {
            vd_p_[n] = 0;
            vd_m_[n] = -vec[n];
        }
    }

    // For each bit in vd_p execute one MVM operation with ia_p_ and one with
    // ia_m_ For positive inputs vd_p: bit 7 is always 0 (sign bit) -> CFG.I_BIT
    // - 1 Subract both results in the analog domain
    for (size_t i_bit = 0; i_bit < CFG.I_BIT - 1; ++i_bit) {
        // Slice input vector
        slice_vd(vd_p_, vd_slice_, n_matrix, i_bit);
        // Calculcate multiplications with negative and positive weights
        if (!CFG.parasitics) {
            for (size_t t_m = 0; t_m < tmp_size; ++t_m) {
                for (size_t n = 0; n < n_matrix; ++n) {
                    tmp_out_fp_[t_m] +=
                        (ia_p_[t_m][n] - ia_m_[t_m][n]) * vd_slice_[n];
                }
            }
        } else {
            par_solver_->compute_currents(vd_slice_, tmp_out_fp_,
                                          m_matrix * split.size(), n_matrix);
        }

        // Addition of the partial results caused by splitted weights
        for (size_t m = 0; m < m_matrix; ++m) {
            for (size_t s = 0; s < split.size(); ++s) {
                res[m] += static_cast<int32_t>(adc_->convert(
                    tmp_out_fp_[m * split.size() + s],
                    (std::pow(2, shift_[s]) * std::pow(2, i_bit)) /
                        i_step_size_[s],
                    0.0, l_name));
            }
        }

        // Reset tmp_out vector
        std::fill(tmp_out_fp_.begin(), tmp_out_fp_.end(), 0);
    }

    // For each bit in vd_m execute one MVM operation with ia_p_ and one with
    // ia_m_ Subract both results in the analog domain
    for (size_t i_bit = 0; i_bit < CFG.I_BIT; ++i_bit) {
        // Slice input vector
        slice_vd(vd_m_, vd_slice_, n_matrix, i_bit);
        // Calculcate multiplications with negative and positive weights
        if (!CFG.parasitics) {
            for (size_t t_m = 0; t_m < tmp_size; ++t_m) {
                for (size_t n = 0; n < n_matrix; ++n) {
                    tmp_out_fp_[t_m] +=
                        (ia_p_[t_m][n] - ia_m_[t_m][n]) * vd_slice_[n];
                }
            }
        } else {
            par_solver_->compute_currents(vd_slice_, tmp_out_fp_, tmp_size,
                                          n_matrix);
        }

        // Addition of the partial results caused by splitted weights
        for (size_t m = 0; m < m_matrix; ++m) {
            for (size_t s = 0; s < split.size(); ++s) {
                res[m] += static_cast<int32_t>(adc_->convert(
                    tmp_out_fp_[m * split.size() + s],
                    (std::pow(2, shift_[s]) * std::pow(2, i_bit)) /
                        -i_step_size_[s],
                    0.0, l_name));
            }
        }

        // Reset tmp_out vector
        std::fill(tmp_out_fp_.begin(), tmp_out_fp_.end(), 0);
    }
}

} // namespace nq
