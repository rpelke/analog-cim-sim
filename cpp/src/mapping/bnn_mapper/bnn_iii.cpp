/******************************************************************************
 * Copyright (C) 2025 Rebecca Pelke                                           *
 * All Rights Reserved                                                        *
 *                                                                            *
 * This work is licensed under the terms described in the LICENSE file        *
 * found in the root directory of this source tree.                           *
 ******************************************************************************/
#include "mapping/bnn_mapper/bnn_iii.h"
#include "helper/config.h"

#include <iostream>

namespace nq {

MapperBnnIII::MapperBnnIII() :
    vd_p_(CFG.capacity().n, 0),
    vd_m_(CFG.capacity().n, 0),
    tmp_out_(CFG.capacity().m, 0.0),
    tmp_out_p_(CFG.capacity().m, 0.0),
    tmp_out_m_(CFG.capacity().m, 0.0),
    Mapper(PROPERTIES) {}

MapperBnnIII::~MapperBnnIII() {}

void MapperBnnIII::d_write(const int32_t *mat, int32_t m_matrix,
                           int32_t n_matrix) {
    for (size_t m = 0; m < m_matrix; ++m) {
        for (size_t n = 0; n < n_matrix; ++n) {
            gd_p_[m][n] = (mat[n_matrix * m + n] + 1) >> 1;
        }
    }

    if (CFG.mvm_profile) {
        // Construct new MVM profile stratum
        float avg_cell_val = get_average_cell_value(gd_p_, std::nullopt,
                                                    m_matrix, n_matrix, 0, 1);
        mvm_prof_cur_strat_ =
            mvm_prof_strat_factory_->get_stratum(std::map<std::string, float>{
                {"rows", n_matrix * PROPERTIES.row_mult},
                {"cols", m_matrix * PROPERTIES.col_mult},
                {"avg_cell_val", avg_cell_val}});
    }
}

void MapperBnnIII::a_write(int32_t m_matrix, int32_t n_matrix) {
    a_write_p_bnn(m_matrix, n_matrix);

    // Set conductance matrix of parasitic solver
    if (CFG.parasitics) {
        par_solver_->set_conductance_matrix(ia_p_, CFG.state_columns(),
                                            CFG.capacity().n);
    }
}

void MapperBnnIII::d_mvm(int32_t *res, const int32_t *vec, const int32_t *mat,
                         int32_t m_matrix, int32_t n_matrix) {
    int32_t vec_sum = 0;

    for (size_t n = 0; n < n_matrix; ++n) {
        vec_sum += vec[n];
        if (vec[n] == +1) {
            vd_p_[n] = 1;
            vd_m_[n] = 0;
        } else if (vec[n] == -1) {
            vd_m_[n] = 1;
            vd_p_[n] = 0;
        } else {
            std::cerr << "BNN input is neither +1 nor -1.";
            abort();
        }
    }

    for (size_t m = 0; m < m_matrix; ++m) {
        res[m] -= vec_sum;
        for (size_t n = 0; n < n_matrix; ++n) {
            res[m] += 2 * (gd_p_[m][n] * vd_p_[n] - gd_p_[m][n] * vd_m_[n]);
        }
    }
}

void MapperBnnIII::a_mvm(int32_t *res, const int32_t *vec, const int32_t *mat,
                         int32_t m_matrix, int32_t n_matrix,
                         const char *l_name) {
    std::fill(tmp_out_.begin(), tmp_out_.end(), 0.0);
    std::fill(tmp_out_p_.begin(), tmp_out_p_.end(), 0.0);
    std::fill(tmp_out_m_.begin(), tmp_out_m_.end(), 0.0);
    int32_t vec_sum = 0;

    for (size_t n = 0; n < n_matrix; ++n) {
        vec_sum += vec[n];
        if (vec[n] == +1) {
            vd_p_[n] = 1;
            vd_m_[n] = 0;
        } else if (vec[n] == -1) {
            vd_m_[n] = 1;
            vd_p_[n] = 0;
        } else {
            std::cerr << "BNN input is neither +1 nor -1.";
            abort();
        }
    }

    if (!CFG.parasitics) {
        for (size_t m = 0; m < m_matrix; ++m) {
            for (size_t n = 0; n < n_matrix; ++n) {
                tmp_out_p_[m] += (ia_p_[m][n] * vd_p_[n]);
                tmp_out_m_[m] += (ia_p_[m][n] * vd_m_[n]);
            }
        }
    } else {
        // Compute separate output currents for vd_p and vd_m (assuming separate
        // cycles)
        par_solver_->compute_currents(vd_p_, tmp_out_p_, m_matrix, n_matrix);
        par_solver_->compute_currents(vd_m_, tmp_out_m_, m_matrix, n_matrix);
    }

    // Remove the HRS current of each active input before the ADC
    const int32_t n_inp_p = (n_matrix + vec_sum) / 2;
    const int32_t n_inp_m = n_matrix - n_inp_p;
    adc_->convert(tmp_out_p_, tmp_out_p_, m_matrix, 2 / i_mm_,
                  -n_inp_p * CFG.HRS, l_name);
    adc_->convert(tmp_out_m_, tmp_out_m_, m_matrix, 2 / i_mm_,
                  -n_inp_m * CFG.HRS, l_name);

    for (size_t m = 0; m < m_matrix; ++m) {
        res[m] += tmp_out_p_[m] - tmp_out_m_[m] - vec_sum;
    }

    if (CFG.mvm_profile) {
        // Profile inputs vd_p and vd_m as separate MVMs
        float avg_input_val_p =
            get_average_input_value(vd_p_, std::nullopt, n_matrix);
        float avg_input_val_m =
            get_average_input_value(vd_m_, std::nullopt, n_matrix);
        profile_mvm(avg_input_val_p, l_name);
        profile_mvm(avg_input_val_m, l_name);
    }
}

} // namespace nq
